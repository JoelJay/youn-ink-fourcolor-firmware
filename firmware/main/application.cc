#include "application.h"

#include "boards/zectrix-s3-epaper-4.2/custom_lcd_display.h"
#include "boards/zectrix-s3-epaper-4.2/config.h"
#include "board.h"
#include "common/photo_storage.h"
#include "common/slideshow_sleep_policy.h"
#include "display.h"
#include "settings.h"
#include "ui/rawdraw_ui_manager.h"
#include "wifi_manager.h"

#include <driver/gpio.h>
#include <esp_attr.h>
#include <esp_mac.h>
#include <esp_log.h>
#include <esp_sleep.h>
#include <esp_sntp.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <esp_wifi.h>

#include <ctime>

// Persists gallery photo index, view mode, and slideshow sync progress across deep sleep.
static RTC_DATA_ATTR slideshow_policy::RtcSlideshowState s_rtc_slideshow_state = {};

namespace {

constexpr char kTag[] = "Application";
constexpr char kSyncNamespace[] = "sync";
constexpr char kSyncIntervalKey[] = "sync_interval";
constexpr char kGalleryNamespace[] = "gallery";
constexpr char kSlideshowIntervalKey[] = "slide_min";
constexpr int kSettingsSlideshowIndex = 3;
constexpr int kSettingsWifiIndex = 5;
constexpr int kSettingsHttpServerIndex = 6;
constexpr int kSettingsLanIpIndex = 7;

std::string FormatMinutesLabel(int minutes) {
    if (minutes <= 0) return "关闭";
    char buf[16];
    snprintf(buf, sizeof(buf), "%dmin", minutes);
    return buf;
}

const char* FormatMinutesLogLabel(int minutes) {
    return minutes <= 0 ? "关闭" : "开启";
}

int NextSlideshowInterval(int current) {
    static constexpr int kOptions[] = {0, 5, 10, 30};
    for (size_t i = 0; i < sizeof(kOptions) / sizeof(kOptions[0]); ++i) {
        if (kOptions[i] == current) {
            return kOptions[(i + 1) % (sizeof(kOptions) / sizeof(kOptions[0]))];
        }
    }
    return 5;
}

void UpdateWifiSettingsItem(rawdraw::SettingsRenderer* renderer, bool connected,
                            const char* value = nullptr) {
    if (!renderer) return;
    renderer->UpdateChecked(kSettingsWifiIndex, connected);
    renderer->UpdateItem(kSettingsWifiIndex, value ? value : (connected ? "已连接" : "未连接"));
}

void UpdateHttpServerSettingsItem(rawdraw::SettingsRenderer* renderer, bool running,
                                  const std::string& ip_address = "") {
    if (!renderer) return;
    std::string value;
    if (running && !ip_address.empty()) {
        value = "http://" + ip_address;
    } else if (!ip_address.empty()) {
        value = ip_address;
    } else {
        value = running ? "已开启" : "已关闭";
    }
    renderer->UpdateChecked(kSettingsHttpServerIndex, running);
    renderer->UpdateItem(kSettingsHttpServerIndex, value);
}

void UpdateLanIpSettingsItem(rawdraw::SettingsRenderer* renderer, const std::string& ip_address) {
    if (!renderer) return;
    renderer->UpdateItem(kSettingsLanIpIndex, ip_address.empty() ? "未获取" : ip_address);
}

void StartSntpClockSyncOnce() {
    static bool s_started = false;
    if (s_started) return;

    setenv("TZ", "CST-8", 1);
    tzset();
    esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "ntp.aliyun.com");
    esp_sntp_setservername(1, "cn.pool.ntp.org");
    esp_sntp_setservername(2, "pool.ntp.org");
    esp_sntp_set_time_sync_notification_cb([](struct timeval*) {
        time_t now = 0;
        time(&now);
        struct tm local_tm = {};
        localtime_r(&now, &local_tm);
        char time_buf[32] = {};
        strftime(time_buf, sizeof(time_buf), "%Y-%m-%d %H:%M:%S", &local_tm);
        ESP_LOGI(kTag, "SNTP time synchronized: %s", time_buf);
        Application::GetInstance().UpdateStatusBarForUi();
    });
    esp_sntp_init();
    s_started = true;
    ESP_LOGI(kTag, "SNTP started: tz=Asia/Shanghai servers=ntp.aliyun.com,cn.pool.ntp.org,pool.ntp.org");
}

bool IsLocalHttpServiceRunning(const ui::RawDrawUiManager* manager) {
    return manager != nullptr && manager->IsHttpServerRunning();
}

int ReadSyncIntervalMinutes() {
    Settings nvs(kSyncNamespace, false);
    return nvs.GetInt(kSyncIntervalKey, 30);
}

bool IsChargingSleepBlocked() {
#if CHARGE_GPIO_AFFECT_SLEEP
    int battery_level = -1;
    bool charging = false;
    bool discharging = false;
    Board::GetInstance().GetBatteryLevel(battery_level, charging, discharging);
    return charging;
#else
    return false;
#endif
}

}  // namespace

Application::Application() = default;

Application::~Application() {
    if (sleep_timer_ != nullptr) {
        esp_timer_stop(sleep_timer_);
        esp_timer_delete(sleep_timer_);
        sleep_timer_ = nullptr;
    }
}

void Application::Initialize() {
    auto& board = Board::GetInstance();
    SetDeviceState(kDeviceStateStarting);

    AudioCodec* codec = board.GetAudioCodec();
    if (codec == nullptr) {
        ESP_LOGE(kTag, "Audio codec is null");
        SetDeviceState(kDeviceStateFatalError);
        return;
    }

    audio_service_.Initialize(codec);
    audio_service_.Start();

    Display* display = board.GetDisplay();
    if (display == nullptr) {
        ESP_LOGW(kTag, "No display available, skipping init");
        SetDeviceState(kDeviceStateFatalError);
        return;
    }
    if (photo_storage_init() == 0) {
        ESP_LOGI(kTag, "Photo storage ready (%d photos)", photo_get_count());
    } else {
        ESP_LOGW(kTag, "Photo storage init failed");
    }

    const esp_reset_reason_t reset_reason = esp_reset_reason();
    const esp_sleep_wakeup_cause_t wakeup_cause = esp_sleep_get_wakeup_cause();
    const bool is_deep_sleep_wake = (reset_reason == ESP_RST_DEEPSLEEP);
    const bool is_timer_wake = is_deep_sleep_wake && (wakeup_cause == ESP_SLEEP_WAKEUP_TIMER);
    const bool is_ext0_wake = is_deep_sleep_wake && (wakeup_cause == ESP_SLEEP_WAKEUP_EXT0);
    ESP_LOGI(kTag, "Boot wake info: reset_reason=%d wakeup_cause=%d timer=%d ext0=%d",
             static_cast<int>(reset_reason), static_cast<int>(wakeup_cause),
             is_timer_wake ? 1 : 0, is_ext0_wake ? 1 : 0);

    auto* lcd = static_cast<CustomLcdDisplay*>(display);
    rawdraw_ui_manager_ = std::make_unique<ui::RawDrawUiManager>();
    rawdraw_ui_manager_->Init(lcd, [lcd](const rawdraw::Rect&, bool urgent) {
        if (urgent) {
            lcd->RequestUrgentFullRefresh();
        } else {
            lcd->RequestUrgentRefresh();
        }
    }, !is_deep_sleep_wake);

    int slideshow_interval = 5;
    if (auto* sr = rawdraw_ui_manager_->GetSettingsRenderer()) {
        Settings gallery_nvs(kGalleryNamespace, false);
        slideshow_interval = gallery_nvs.GetInt(kSlideshowIntervalKey, 5);
        if (slideshow_interval != 0 && slideshow_interval != 5 &&
            slideshow_interval != 10 && slideshow_interval != 30) {
            slideshow_interval = 5;
        }
        ESP_LOGI(kTag, "Startup gallery slideshow: %s, interval=%s",
                 FormatMinutesLogLabel(slideshow_interval),
                 FormatMinutesLabel(slideshow_interval).c_str());
        rawdraw_ui_manager_->SetGallerySlideshowIntervalMinutes(slideshow_interval);

        std::vector<rawdraw::SettingsItemDef> items;
        items.push_back({"系统", "", nullptr, rawdraw::SettingsItemType::Section, false});
        items.push_back({"重启", "执行", nullptr, rawdraw::SettingsItemType::Action, false,
                         []() { esp_restart(); }});
        items.push_back({"相册", "", nullptr, rawdraw::SettingsItemType::Section, false});
        items.push_back({"轮播间隔", FormatMinutesLabel(slideshow_interval), nullptr,
                         rawdraw::SettingsItemType::Action, false,
                         [this, sr]() {
                             Settings nvs(kGalleryNamespace, true);
                             const int current = nvs.GetInt(kSlideshowIntervalKey, 5);
                             const int next = NextSlideshowInterval(current);
                             nvs.SetInt(kSlideshowIntervalKey, next);
                             if (rawdraw_ui_manager_) {
                                 rawdraw_ui_manager_->SetGallerySlideshowIntervalMinutes(next);
                             }
                             SaveGalleryStateToRtc();
                             sr->UpdateItem(kSettingsSlideshowIndex, FormatMinutesLabel(next));
                             ArmSyncSleepTimer();
                         }});
        items.push_back({"网络", "", nullptr, rawdraw::SettingsItemType::Section, false});
        items.push_back({"Wi-Fi", "未连接", nullptr, rawdraw::SettingsItemType::Checkbox, false,
                         [this, sr]() {
                             auto& wifi = WifiManager::GetInstance();
                             if (wifi_connected_.load(std::memory_order_acquire) || wifi.IsConnected()) {
                                 ESP_LOGI(kTag, "Wi-Fi setting toggled OFF");
                                 if (rawdraw_ui_manager_ && rawdraw_ui_manager_->IsLanHttpServerRunning()) {
                                     rawdraw_ui_manager_->StopLanHttpServer();
                                     UpdateHttpServerSettingsItem(sr, false);
                                 }
                                 wifi.StopStation();
                                 wifi_connected_.store(false, std::memory_order_release);
                                 UpdateWifiSettingsItem(sr, false);
                                 UpdateLanIpSettingsItem(sr, "");
                             } else {
                                 ESP_LOGI(kTag, "Wi-Fi setting toggled ON");
                                 UpdateWifiSettingsItem(sr, false, "连接中");
                                 wifi.StartStation();
                             }
                             UpdateStatusBarForUi();
                         }});
        items.push_back({"局域网服务", "已关闭", nullptr, rawdraw::SettingsItemType::Checkbox, false,
                         [this, sr]() {
                             if (!rawdraw_ui_manager_) return;
                             if (rawdraw_ui_manager_->IsLanHttpServerRunning()) {
                                 ESP_LOGI(kTag, "LAN HTTP server toggled OFF");
                                 rawdraw_ui_manager_->StopLanHttpServer();
                                 lan_http_was_running_ = false;
                                 UpdateHttpServerSettingsItem(sr, false);
                                 UpdateStatusBarForUi();
                                 ArmSyncSleepTimer();
                                 return;
                             }

                             auto& wifi = WifiManager::GetInstance();
                             if (!wifi_connected_.load(std::memory_order_acquire) && !wifi.IsConnected()) {
                                 ESP_LOGW(kTag, "LAN HTTP server requires WiFi connection");
                                 UpdateHttpServerSettingsItem(sr, false, "需先连接WiFi");
                                 UpdateStatusBarForUi();
                                 return;
                             }
                             const std::string ip = wifi.GetIpAddress();
                             if (ip.empty()) {
                                 ESP_LOGW(kTag, "LAN HTTP server requires station IP");
                                 UpdateHttpServerSettingsItem(sr, false, "等待IP");
                                 UpdateStatusBarForUi();
                                 return;
                             }
                             const bool started = rawdraw_ui_manager_->StartLanHttpServer(ip);
                             ESP_LOGI(kTag, "LAN HTTP server toggled ON: started=%d url=http://%s/",
                                      started ? 1 : 0, ip.c_str());
                             if (started) {
                                 lan_http_was_running_ = true;
                                 scheduled_sleep_pending_.store(false, std::memory_order_release);
                                 if (sleep_timer_ != nullptr) {
                                     esp_timer_stop(sleep_timer_);
                                     ESP_LOGI(kTag, "Sync sleep timer paused while LAN HTTP server is running");
                                 }
                             }
                             UpdateHttpServerSettingsItem(sr, started, started ? ip : "");
                             UpdateLanIpSettingsItem(sr, started ? ip : WifiManager::GetInstance().GetIpAddress());
                             UpdateStatusBarForUi();
                         }});
        items.push_back({"局域网IP", "未获取", nullptr, rawdraw::SettingsItemType::Normal, false});
        items.push_back({"省电模式", "手动进入", nullptr,
                         rawdraw::SettingsItemType::Action, false,
                         [this]() {
                             ESP_LOGI(kTag, "Manual sleep requested from settings");
                             EnterManualSleep();
                         }});
        items.push_back({"关于", "", nullptr, rawdraw::SettingsItemType::Section, false});
        items.push_back({"固件", PROJECT_VER, nullptr, rawdraw::SettingsItemType::Normal, false});
        sr->SetItems(items);
        sr->SetFirmwareVersion("v" PROJECT_VER);

        uint8_t mac_bytes[6] = {};
        esp_read_mac(mac_bytes, ESP_MAC_WIFI_STA);
        char mac_str[18];
        snprintf(mac_str, sizeof(mac_str), "%02X:%02X:%02X:%02X:%02X:%02X",
                 mac_bytes[0], mac_bytes[1], mac_bytes[2],
                 mac_bytes[3], mac_bytes[4], mac_bytes[5]);
        sr->SetDeviceInfo(mac_str, "ESP32-S3");
    }

    ESP_LOGI(kTag, "Rawdraw gallery UI initialized");

    slideshow_policy::WakeActionInput wake_input;
    wake_input.is_deep_sleep_wake = is_deep_sleep_wake;
    wake_input.is_timer_wake = is_timer_wake;
    wake_input.is_ext0_wake = is_ext0_wake;
    wake_input.sync_interval_min = ReadSyncIntervalMinutes();
    wake_input.slideshow_interval_min = slideshow_interval;
    const auto wake_action = slideshow_policy::EvaluateWakeAction(wake_input, s_rtc_slideshow_state);

    if (wake_action.restore_rtc_gallery_state) {
        RestoreGalleryStateFromRtc();
    }

    // Set up WiFi status callback to update StatusBar
    board.SetNetworkEventCallback([this](NetworkEvent event, const std::string& data) {
        switch (event) {
            case NetworkEvent::Connected: {
                ESP_LOGI(kTag, "WiFi connected: %s", data.c_str());
                wifi_connected_.store(true, std::memory_order_release);
                StartSntpClockSyncOnce();
                if (rawdraw_ui_manager_) {
                    const std::string ip = data.empty() ? WifiManager::GetInstance().GetIpAddress() : data;
                    if (auto* sr = rawdraw_ui_manager_->GetSettingsRenderer()) {
                        const bool lan_running = rawdraw_ui_manager_->IsLanHttpServerRunning();
                        UpdateHttpServerSettingsItem(sr, lan_running, lan_running ? ip : "");
                        UpdateLanIpSettingsItem(sr, ip);
                    }
                }
                if (rawdraw_ui_manager_ &&
                    rawdraw_ui_manager_->GetCurrentPage() == ui::RawDrawPageId::APTransfer &&
                    !rawdraw_ui_manager_->IsApTransferModeRunning()) {
                    ESP_LOGI(kTag, "WiFi connected while config page is visible, returning to gallery");
                    rawdraw_ui_manager_->SwitchPage(ui::RawDrawPageId::Gallery);
                }
                UpdateStatusBarForUi();
                ArmSyncSleepTimer();
                break;
            }
            case NetworkEvent::Disconnected:
                ESP_LOGI(kTag, "WiFi disconnected");
                wifi_connected_.store(false, std::memory_order_release);
                if (rawdraw_ui_manager_ && rawdraw_ui_manager_->IsLanHttpServerRunning()) {
                    rawdraw_ui_manager_->StopLanHttpServer();
                    lan_http_was_running_ = false;
                }
                UpdateStatusBarForUi();
                break;
            case NetworkEvent::Connecting:
            case NetworkEvent::Scanning:
                wifi_connected_.store(false, std::memory_order_release);
                UpdateStatusBarForUi();
                break;
            case NetworkEvent::WifiConfigModeEnter:
                ESP_LOGI(kTag, "WiFi config mode entered: %s", data.c_str());
                wifi_connected_.store(false, std::memory_order_release);
                if (rawdraw_ui_manager_) {
                    auto& wifi = WifiManager::GetInstance();
                    rawdraw_ui_manager_->ShowWifiConfigPage(wifi.GetApSsid(),
                                                            wifi.GetApPassword(),
                                                            wifi.GetApWebUrl());
                }
                UpdateStatusBarForUi();
                break;
            case NetworkEvent::WifiConfigModeExit:
                if (rawdraw_ui_manager_ &&
                    rawdraw_ui_manager_->GetCurrentPage() == ui::RawDrawPageId::APTransfer &&
                    !rawdraw_ui_manager_->IsApTransferModeRunning()) {
                    ESP_LOGI(kTag, "WiFi config AP exited, returning to gallery");
                    rawdraw_ui_manager_->SwitchPage(ui::RawDrawPageId::Gallery);
                }
                wifi_connected_.store(WifiManager::GetInstance().IsConnected(),
                                      std::memory_order_release);
                UpdateStatusBarForUi();
                break;
            case NetworkEvent::ModemDetecting:
            case NetworkEvent::ModemErrorNoSim:
            case NetworkEvent::ModemErrorRegDenied:
            case NetworkEvent::ModemErrorInitFailed:
            case NetworkEvent::ModemErrorTimeout:
                wifi_connected_.store(false, std::memory_order_release);
                UpdateStatusBarForUi();
                break;
        }
    });

    SetDeviceState(kDeviceStateIdle);

    if (wake_action.advance_slideshow_on_boot) {
        ESP_LOGI(kTag, "Timer wake from deep sleep (sync_due=%d): advancing gallery slideshow",
                 wake_action.sync_due ? 1 : 0);
        const bool advanced = rawdraw_ui_manager_ && rawdraw_ui_manager_->AdvanceGallerySlideshow();
        if (!advanced && wake_action.start_wifi_on_boot && rawdraw_ui_manager_) {
            rawdraw_ui_manager_->RequestActivePageRefresh();
        }
        if (wake_action.start_wifi_on_boot) {
            EnsureNetworkStarted();
            ArmSyncSleepTimer();
            return;
        }

        // Timer-only slideshow wake: skip Wi-Fi, wait for panel refresh, and sleep again.
        WaitForDisplayRefreshComplete();
        if (!user_interacted_.load(std::memory_order_acquire) && !IsChargingSleepBlocked()) {
            EnterScheduledSleep();
            return;
        }
        if (user_interacted_.load(std::memory_order_acquire)) {
            EnsureNetworkStarted();
        }
        ArmSyncSleepTimer();
        return;
    }

    if (is_deep_sleep_wake) {
        ESP_LOGI(kTag, "Interactive wake from deep sleep: flash activity LED and refresh restored UI");
        board.FlashActivityLed();
        if (rawdraw_ui_manager_) {
            rawdraw_ui_manager_->RequestActivePageRefresh();
        }
    }

    // Start network (non-blocking, WiFi connects asynchronously) and arm idle sleep timer
    EnsureNetworkStarted();
    ArmSyncSleepTimer();
}

void Application::OnUpClick() {
    ESP_LOGI(kTag, "UP click");
    ResetIdleSleepTimer();
    Board::GetInstance().FlashActivityLed();
    if (rawdraw_ui_manager_) {
        rawdraw_ui_manager_->HandleInput(rawdraw::ButtonEvent{rawdraw::ButtonEvent::kUpClick});
    }
}

void Application::OnDownClick() {
    ESP_LOGI(kTag, "DOWN click");
    ResetIdleSleepTimer();
    Board::GetInstance().FlashActivityLed();
    if (rawdraw_ui_manager_) {
        rawdraw_ui_manager_->HandleInput(rawdraw::ButtonEvent{rawdraw::ButtonEvent::kDownClick});
    }
}

void Application::OnUpLongPress() {
    ESP_LOGI(kTag, "UP long press");
    NoteButtonActivity();
    if (rawdraw_ui_manager_ &&
        rawdraw_ui_manager_->GetCurrentPage() == ui::RawDrawPageId::Settings) {
        ESP_LOGI(kTag, "UP long press - leaving settings");
        rawdraw_ui_manager_->SwitchPage(ui::RawDrawPageId::Gallery);
    }
}

void Application::OnDownLongPress() {
    ESP_LOGI(kTag, "DOWN long press");
    NoteButtonActivity();
    if (rawdraw_ui_manager_) {
        ESP_LOGI(kTag, "DOWN long press - entering settings");
        rawdraw_ui_manager_->SwitchPage(ui::RawDrawPageId::Settings);
    }
}

void Application::OnWifiConfigComboLongPress() {
    ESP_LOGI(kTag, "UP+DOWN long press");
    NoteButtonActivity();
    EnterWifiConfigMode();
}

void Application::OnBootClick() {
    ESP_LOGI(kTag, "BOOT click");
    ResetIdleSleepTimer();
    Board::GetInstance().FlashActivityLed();
    if (rawdraw_ui_manager_) {
        rawdraw_ui_manager_->HandleInput(rawdraw::ButtonEvent{rawdraw::ButtonEvent::kBootClick});
    }
}

void Application::OnBootLongPress() {
    ESP_LOGI(kTag, "BOOT long press");
    NoteButtonActivity();
    if (WifiManager::GetInstance().IsConfigMode()) {
        ESP_LOGI(kTag, "BOOT long press - exiting WiFi config AP");
        if (rawdraw_ui_manager_) {
            rawdraw_ui_manager_->SwitchPage(ui::RawDrawPageId::Gallery);
        }
        WifiManager::GetInstance().StartStation();
        return;
    }
    if (rawdraw_ui_manager_) {
        rawdraw_ui_manager_->HandleInput(rawdraw::ButtonEvent{rawdraw::ButtonEvent::kBootLongPress});
    }
}

void Application::NoteButtonActivity() {
    ResetIdleSleepTimer();
    Board::GetInstance().FlashActivityLed();
    if (rawdraw_ui_manager_) {
        rawdraw_ui_manager_->RequestActivePageRefresh();
    }
}

void Application::ResetIdleSleepTimer() {
    user_interacted_.store(true, std::memory_order_release);
    scheduled_sleep_pending_.store(false, std::memory_order_release);
    EnsureNetworkStarted();
    ArmSyncSleepTimer();
}

void Application::EnsureNetworkStarted() {
    if (!network_requested_.exchange(true, std::memory_order_acq_rel)) {
        Board::GetInstance().RequestNetwork();
    }
}

void Application::SaveGalleryStateToRtc() {
    int selected_index = 0;
    slideshow_policy::GalleryViewMode mode = slideshow_policy::GalleryViewMode::kMemoryCard;
    int slideshow_interval = 0;
    if (rawdraw_ui_manager_) {
        slideshow_interval = rawdraw_ui_manager_->GetGallerySlideshowIntervalMinutes();
        if (auto* gallery = rawdraw_ui_manager_->GetPhotoGalleryRenderer()) {
            selected_index = gallery->GetSelectedIndex();
            mode = gallery->IsFullscreenMode()
                ? slideshow_policy::GalleryViewMode::kFullscreen
                : slideshow_policy::GalleryViewMode::kMemoryCard;
        }
    }
    slideshow_policy::SaveRtcSlideshowState(s_rtc_slideshow_state,
                                            selected_index,
                                            mode,
                                            slideshow_interval);
    ESP_LOGI(kTag, "Saved gallery RTC state: index=%d mode=%s slide_min=%d sync_min=%d wakes=%u",
             static_cast<int>(s_rtc_slideshow_state.selected_photo_index),
             mode == slideshow_policy::GalleryViewMode::kFullscreen ? "fullscreen" : "memory_card",
             static_cast<int>(s_rtc_slideshow_state.slideshow_interval_min),
             static_cast<int>(s_rtc_slideshow_state.minutes_since_sync),
             static_cast<unsigned>(s_rtc_slideshow_state.slideshow_wake_count));
}

bool Application::RestoreGalleryStateFromRtc() {
    if (!rawdraw_ui_manager_) {
        return false;
    }
    auto* gallery = rawdraw_ui_manager_->GetPhotoGalleryRenderer();
    if (!gallery) {
        return false;
    }
    const auto restored = slideshow_policy::RestoreRtcSlideshowState(
        s_rtc_slideshow_state, gallery->GetPhotoCount());
    if (!restored.valid) {
        return false;
    }
    gallery->SetSelectedIndex(restored.selected_photo_index);
    gallery->SetDisplayMode(restored.mode == slideshow_policy::GalleryViewMode::kFullscreen
        ? rawdraw::PhotoGalleryRenderer::kFullscreenMode
        : rawdraw::PhotoGalleryRenderer::kMemoryCardMode);
    ESP_LOGI(kTag, "Restored gallery RTC state: index=%d/%d mode=%s",
             restored.selected_photo_index,
             gallery->GetPhotoCount(),
             restored.mode == slideshow_policy::GalleryViewMode::kFullscreen ? "fullscreen" : "memory_card");
    return true;
}

void Application::WaitForDisplayRefreshComplete(uint32_t timeout_ms) {
    const int64_t start_us = esp_timer_get_time();
    const int64_t timeout_us = static_cast<int64_t>(timeout_ms) * 1000LL;
    bool waited = false;
    while (true) {
        const bool pending = rawdraw_ui_manager_ && rawdraw_ui_manager_->IsDisplayRefreshPending();
        const bool epd_busy = (gpio_get_level(static_cast<gpio_num_t>(EPD_BUSY_PIN)) == 0);
        if (!pending && !epd_busy) {
            break;
        }
        waited = true;
        if ((esp_timer_get_time() - start_us) >= timeout_us) {
            ESP_LOGW(kTag, "Timed out waiting for e-paper refresh before deep sleep (%u ms)",
                     static_cast<unsigned>(timeout_ms));
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    if (waited) {
        ESP_LOGI(kTag, "E-paper refresh completed in %lld ms",
                 static_cast<long long>((esp_timer_get_time() - start_us) / 1000LL));
    }
}

void Application::CheckLanHttpServerIdleTimeout() {
    if (!rawdraw_ui_manager_) {
        return;
    }
    const bool lan_running = rawdraw_ui_manager_->IsLanHttpServerRunning();
    if (!lan_running) {
        if (lan_http_was_running_) {
            lan_http_was_running_ = false;
            ESP_LOGI(kTag, "LAN HTTP server stopped; refreshing UI and re-arming sleep timer");
            UpdateStatusBarForUi();
            ArmSyncSleepTimer();
        }
        return;
    }

    lan_http_was_running_ = true;
    const int64_t last_activity_us = rawdraw_ui_manager_->GetLanHttpLastActivityUs();
    if (slideshow_policy::IsLanHttpServerIdleExpired(last_activity_us, esp_timer_get_time())) {
        ESP_LOGI(kTag, "LAN HTTP server idle timeout (%lld ms); stopping server and resuming deep sleep",
                 static_cast<long long>(slideshow_policy::kLanHttpIdleTimeoutMs));
        rawdraw_ui_manager_->StopLanHttpServer();
        lan_http_was_running_ = false;
        UpdateStatusBarForUi();
        ArmSyncSleepTimer();
    }
}

void Application::EnterWifiConfigMode() {
    if (rawdraw_ui_manager_ && rawdraw_ui_manager_->IsLanHttpServerRunning()) {
        rawdraw_ui_manager_->StopLanHttpServer();
        lan_http_was_running_ = false;
    }
    wifi_connected_.store(false, std::memory_order_release);
    ESP_LOGI(kTag, "Entering WiFi config mode by long press");
    WifiManager::GetInstance().StartConfigAp();
    if (rawdraw_ui_manager_ && WifiManager::GetInstance().IsConfigMode()) {
        auto& wifi = WifiManager::GetInstance();
        rawdraw_ui_manager_->ShowWifiConfigPage(wifi.GetApSsid(),
                                                wifi.GetApPassword(),
                                                wifi.GetApWebUrl());
    }
    UpdateStatusBarForUi();
    ArmSyncSleepTimer();
}

void Application::ArmSyncSleepTimer() {
    slideshow_policy::SleepScheduleInput input;
    input.http_server_running = IsLocalHttpServiceRunning(rawdraw_ui_manager_.get());
    input.wifi_config_mode = WifiManager::GetInstance().IsConfigMode();
    input.charging_blocks_sleep = false;  // Evaluated at sleep entry so unplugging resumes sleep
    input.slideshow_interval_min = rawdraw_ui_manager_
        ? rawdraw_ui_manager_->GetGallerySlideshowIntervalMinutes()
        : 0;
    input.photo_count = (rawdraw_ui_manager_ && rawdraw_ui_manager_->GetPhotoGalleryRenderer())
        ? rawdraw_ui_manager_->GetPhotoGalleryRenderer()->GetPhotoCount()
        : 0;
    input.sync_interval_min = ReadSyncIntervalMinutes();

    const auto decision = slideshow_policy::ComputeSleepSchedule(input);
    if (!decision.allow_scheduled_sleep) {
        scheduled_sleep_pending_.store(false, std::memory_order_release);
        if (sleep_timer_ != nullptr) {
            esp_timer_stop(sleep_timer_);
        }
        if (input.http_server_running) {
            ESP_LOGI(kTag, "Sync sleep timer skipped while local HTTP transfer service is running");
        } else if (input.wifi_config_mode) {
            ESP_LOGI(kTag, "Sync sleep timer skipped while WiFi config mode is active");
        } else {
            ESP_LOGI(kTag, "Sync sleep interval: 关闭");
        }
        return;
    }

    if (sleep_timer_ == nullptr) {
        esp_timer_create_args_t args = {};
        args.callback = [](void* arg) {
            static_cast<Application*>(arg)->scheduled_sleep_pending_.store(true, std::memory_order_release);
        };
        args.arg = this;
        args.dispatch_method = ESP_TIMER_TASK;
        args.name = "app_sync_sleep";
        ESP_ERROR_CHECK(esp_timer_create(&args, &sleep_timer_));
    }
    esp_timer_stop(sleep_timer_);
    const int64_t delay_us = decision.idle_timeout_ms * 1000LL;
    ESP_LOGI(kTag, "Scheduling deep sleep in %lld ms (slide_min=%d, timer_wake=%d)",
             static_cast<long long>(decision.idle_timeout_ms),
             input.slideshow_interval_min,
             decision.enable_timer_wakeup ? 1 : 0);
    ESP_ERROR_CHECK(esp_timer_start_once(sleep_timer_, delay_us));
}

void Application::EnterScheduledSleep() {
    slideshow_policy::SleepScheduleInput input;
    input.http_server_running = IsLocalHttpServiceRunning(rawdraw_ui_manager_.get());
    input.wifi_config_mode = WifiManager::GetInstance().IsConfigMode();
    input.charging_blocks_sleep = IsChargingSleepBlocked();
    input.slideshow_interval_min = rawdraw_ui_manager_
        ? rawdraw_ui_manager_->GetGallerySlideshowIntervalMinutes()
        : 0;
    input.photo_count = (rawdraw_ui_manager_ && rawdraw_ui_manager_->GetPhotoGalleryRenderer())
        ? rawdraw_ui_manager_->GetPhotoGalleryRenderer()->GetPhotoCount()
        : 0;
    input.sync_interval_min = ReadSyncIntervalMinutes();

    const auto decision = slideshow_policy::ComputeSleepSchedule(input);
    if (!decision.allow_scheduled_sleep) {
        if (input.http_server_running) {
            ESP_LOGI(kTag, "Scheduled sleep skipped: local HTTP transfer service is running");
        } else if (input.wifi_config_mode) {
            ESP_LOGI(kTag, "Scheduled sleep skipped: WiFi config mode is active");
        } else if (input.charging_blocks_sleep) {
            ESP_LOGI(kTag, "Scheduled sleep deferred while charging (CHARGE_GPIO_AFFECT_SLEEP=1)");
            ArmSyncSleepTimer();
        }
        return;
    }

    WaitForDisplayRefreshComplete();
    SaveGalleryStateToRtc();

    ESP_LOGI(kTag, "Entering scheduled deep sleep (timer_wake=%d, interval=%d min); BOOT wakes device",
             decision.enable_timer_wakeup ? 1 : 0,
             input.slideshow_interval_min);
    if (network_requested_.load(std::memory_order_acquire)) {
        wifi_connected_.store(false, std::memory_order_release);
        esp_wifi_disconnect();
        esp_wifi_stop();
    }
    if (decision.enable_timer_wakeup) {
        esp_sleep_enable_timer_wakeup(decision.timer_wakeup_us);
    } else {
        esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
    }
    esp_sleep_enable_ext0_wakeup(static_cast<gpio_num_t>(BOOT_BUTTON_GPIO), 0);
    esp_deep_sleep_start();
}

void Application::EnterManualSleep() {
    ESP_LOGI(kTag, "Entering manual deep sleep; stopping local services and WiFi");
    scheduled_sleep_pending_.store(false, std::memory_order_release);
    if (sleep_timer_ != nullptr) {
        esp_timer_stop(sleep_timer_);
    }
    if (rawdraw_ui_manager_ && rawdraw_ui_manager_->IsHttpServerRunning()) {
        rawdraw_ui_manager_->StopApTransferMode();
        lan_http_was_running_ = false;
    }
    if (network_requested_.load(std::memory_order_acquire)) {
        wifi_connected_.store(false, std::memory_order_release);
        esp_wifi_disconnect();
        esp_wifi_stop();
    }
    UpdateStatusBarForUi();
    vTaskDelay(pdMS_TO_TICKS(300));
    WaitForDisplayRefreshComplete();
    SaveGalleryStateToRtc();
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
    esp_sleep_enable_ext0_wakeup(static_cast<gpio_num_t>(BOOT_BUTTON_GPIO), 0);
    esp_deep_sleep_start();
}

void Application::Run() {
    while (true) {
        if (rawdraw_ui_manager_) {
            rawdraw_ui_manager_->PumpClockRefresh();
        }
        CheckLanHttpServerIdleTimeout();
        if (scheduled_sleep_pending_.exchange(false, std::memory_order_acq_rel)) {
            EnterScheduledSleep();
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

bool Application::SetDeviceState(DeviceState state) {
    const DeviceState old_state = state_.exchange(state, std::memory_order_acq_rel);
    ESP_LOGI(kTag, "State %d -> %d", old_state, state);
    return true;
}

void Application::Schedule(std::function<void()>&& callback) {
    if (callback) {
        callback();
    }
}

void Application::PlaySound(const std::string_view& sound) {
    audio_service_.PlaySound(sound);
}

void Application::PlaySound(const std::string_view& sound, int duration_ms) {
    audio_service_.PlaySound(sound, duration_ms);
}

void Application::MuteSound() {
    audio_service_.MuteOutput();
}

void Application::StopSound() {
    audio_service_.ResetDecoder();
}

bool Application::CanEnterSleepMode() const {
    return false;
}

void Application::UpdateStatusBarForUi() {
    auto& board = Board::GetInstance();
    int battery_level = -1;
    bool charging = false;
    bool discharging = false;
    board.GetBatteryLevel(battery_level, charging, discharging);

    if (rawdraw_ui_manager_) {
        const bool wifi_connected = wifi_connected_.load(std::memory_order_acquire);
        const bool http_server_running = rawdraw_ui_manager_->IsHttpServerRunning();
        ui::RawDrawStatusBarData data = rawdraw_ui_manager_->GetStatusBarData();
        data.page_title = ui::RawDrawUiManager::GetPageTitle(rawdraw_ui_manager_->GetCurrentPage());
        data.wifi_connected = wifi_connected;
        data.server_connected = http_server_running;
        data.battery_level = battery_level;
        data.battery_charging = charging;
        rawdraw_ui_manager_->UpdateStatusBar(data);
        UpdateWifiSettingsItem(rawdraw_ui_manager_->GetSettingsRenderer(), wifi_connected);
        const std::string lan_ip = wifi_connected ? WifiManager::GetInstance().GetIpAddress() : "";
        UpdateLanIpSettingsItem(rawdraw_ui_manager_->GetSettingsRenderer(), lan_ip);
        UpdateHttpServerSettingsItem(rawdraw_ui_manager_->GetSettingsRenderer(),
                                     rawdraw_ui_manager_->IsLanHttpServerRunning(),
                                     rawdraw_ui_manager_->IsLanHttpServerRunning()
                                         ? lan_ip
                                         : "");
        rawdraw_ui_manager_->RequestActivePageRefresh();
    }
    return;
}
