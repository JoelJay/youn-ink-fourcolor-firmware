#include "application.h"

#include "boards/zectrix-s3-epaper-4.2/custom_lcd_display.h"
#include "boards/zectrix-s3-epaper-4.2/config.h"
#include "board.h"
#include "common/epaper_sync_client.h"
#include "common/schedule_sync_client.h"
#include "common/tts_announcer.h"
#include "common/voice_command.h"
#include <esp_heap_caps.h>
#include "common/photo_storage.h"
#include "display.h"
#include "settings.h"
#include "ui/rawdraw_ui_manager.h"
#include "wifi_manager.h"

#include <esp_mac.h>
#include <esp_log.h>
#include <esp_sleep.h>
#include <esp_sntp.h>
#include <esp_system.h>
#include <esp_wifi.h>

#include <ctime>
#include <mutex>

namespace {

constexpr char kTag[] = "Application";
constexpr char kSyncNamespace[] = "sync";
constexpr char kSyncIntervalKey[] = "sync_interval";
constexpr char kGalleryNamespace[] = "gallery";
constexpr char kSlideshowIntervalKey[] = "slide_min";
constexpr int kSettingsSlideshowIndex = 3;
constexpr int kSettingsWifiIndex = 5;
constexpr int kSettingsScheduleSyncIndex = 6;
constexpr int kEmptyScheduleRetrySeconds = 300;
constexpr int kSettingsHttpServerIndex = 7;
constexpr int kSettingsLanIpIndex = 8;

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

}  // namespace

Application::Application() = default;

Application::~Application() {
    if (sleep_timer_ != nullptr) {
        esp_timer_stop(sleep_timer_);
        esp_timer_delete(sleep_timer_);
        sleep_timer_ = nullptr;
    }
    if (schedule_refresh_timer_ != nullptr) {
        esp_timer_stop(schedule_refresh_timer_);
        esp_timer_delete(schedule_refresh_timer_);
        schedule_refresh_timer_ = nullptr;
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

    if (epaper_sync_init() == 0) {
        ESP_LOGI(kTag, "NAS e-paper sync client ready");
        epaper_sync_set_frame_callback([](const char* photo_id) {
            ESP_LOGI(kTag, "NAS frame ready: %s", photo_id);
            auto& app = Application::GetInstance();
            if (auto* mgr = app.GetRawDrawUiManager()) {
                mgr->SwitchPage(ui::RawDrawPageId::Gallery);
                mgr->ShowPhotoById(photo_id);
            }
        });
        epaper_sync_set_done_callback([](int next_sync_seconds) {
            ESP_LOGI(kTag, "NAS sync done, sleep in %d seconds", next_sync_seconds);
            auto& app = Application::GetInstance();
            if (auto* mgr = app.GetRawDrawUiManager()) {
                if (mgr->IsLanHttpServerRunning() || mgr->GetGallerySlideshowIntervalMinutes() > 0) {
                    ESP_LOGI(kTag, "Skipping auto-sleep: LAN server or slideshow active");
                    return;
                }
            }
            esp_wifi_disconnect();
            esp_wifi_stop();
            if (next_sync_seconds > 0) {
                uint64_t sleep_us = (uint64_t)next_sync_seconds * 1000000ULL;
                esp_sleep_enable_timer_wakeup(sleep_us);
            }
            esp_sleep_enable_ext0_wakeup(static_cast<gpio_num_t>(BOOT_BUTTON_GPIO), 0);
            ESP_LOGI(kTag, "Entering deep sleep (timer=%ds, BOOT button wakes)", next_sync_seconds);
            esp_deep_sleep_start();
        });
    } else {
        ESP_LOGI(kTag, "NAS sync not configured (epaper), running in standalone mode");
    }

    if (schedule_sync_init() == 0) {
        ESP_LOGI(kTag, "Schedule sync client ready (fetch deferred until WiFi connects)");
    } else {
        ESP_LOGI(kTag, "Schedule sync not configured");
    }

    if (tts_announcer_init() == 0) {
        ESP_LOGI(kTag, "TTS announcer ready");
    } else {
        ESP_LOGI(kTag, "TTS announcer not configured");
    }

    if (voice_command_init() == 0) {
        ESP_LOGI(kTag, "Voice command ready");
    }

    auto* lcd = static_cast<CustomLcdDisplay*>(display);
    rawdraw_ui_manager_ = std::make_unique<ui::RawDrawUiManager>();
    rawdraw_ui_manager_->Init(lcd, [lcd](const rawdraw::Rect&, bool urgent) {
        if (urgent) {
            lcd->RequestUrgentFullRefresh();
        } else {
            lcd->RequestUrgentRefresh();
        }
    });

    // Boot always lands on the home launcher; schedule data (if configured)
    // is loaded in the background once WiFi connects.

    if (auto* sr = rawdraw_ui_manager_->GetSettingsRenderer()) {
        Settings gallery_nvs(kGalleryNamespace, false);
        int slideshow_interval = gallery_nvs.GetInt(kSlideshowIntervalKey, 5);
        if (slideshow_interval != 0 && slideshow_interval != 5 &&
            slideshow_interval != 10 && slideshow_interval != 30) {
            slideshow_interval = 5;
        }
        ESP_LOGI(kTag, "Startup gallery fullscreen slideshow: %s, interval=%s",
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
                             if (next > 0 && sleep_timer_ != nullptr) {
                                 esp_timer_stop(sleep_timer_);
                                 ESP_LOGI(kTag, "Sync sleep timer paused while gallery slideshow is enabled");
                             } else if (next <= 0 &&
                                        (wifi_connected_.load(std::memory_order_acquire) ||
                                         WifiManager::GetInstance().IsConnected())) {
                                 ArmSyncSleepTimer();
                             }
                             sr->UpdateItem(kSettingsSlideshowIndex, FormatMinutesLabel(next));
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
        items.push_back({"日程同步", "点击测试", nullptr,
                         rawdraw::SettingsItemType::Action, false,
                         [this, sr]() {
                             auto& wifi = WifiManager::GetInstance();
                             if (!wifi_connected_.load(std::memory_order_acquire) && !wifi.IsConnected()) {
                                 ESP_LOGW(kTag, "Manual schedule sync requires WiFi connection");
                                 sr->UpdateItem(kSettingsScheduleSyncIndex, "WiFi未连接");
                                 if (rawdraw_ui_manager_) {
                                     rawdraw_ui_manager_->RequestActivePageRefresh();
                                 }
                                 return;
                             }
                             if (!schedule_sync_is_configured()) {
                                 ESP_LOGW(kTag, "Manual schedule sync is not configured");
                                 sr->UpdateItem(kSettingsScheduleSyncIndex, "未配置NAS");
                                 if (rawdraw_ui_manager_) {
                                     rawdraw_ui_manager_->RequestActivePageRefresh();
                                 }
                                 return;
                             }

                             ESP_LOGI(kTag, "Manual schedule sync requested from settings");
                             const int task_count = LoadScheduleForUi();
                             if (task_count > 0) {
                                 char result[24];
                                 snprintf(result, sizeof(result), "成功 %d条", task_count);
                                 sr->UpdateItem(kSettingsScheduleSyncIndex, result);
                                 rawdraw_ui_manager_->SwitchPage(ui::RawDrawPageId::ScheduleOverview);
                             } else {
                                 sr->UpdateItem(kSettingsScheduleSyncIndex,
                                                task_count == 0 ? "暂无日程" : "同步失败");
                                 if (rawdraw_ui_manager_) {
                                     rawdraw_ui_manager_->RequestActivePageRefresh();
                                 }
                             }
                         }});
        items.push_back({"局域网服务", "已关闭", nullptr, rawdraw::SettingsItemType::Checkbox, false,
                         [this, sr]() {
                             if (!rawdraw_ui_manager_) return;
                             if (rawdraw_ui_manager_->IsLanHttpServerRunning()) {
                                 ESP_LOGI(kTag, "LAN HTTP server toggled OFF");
                                 rawdraw_ui_manager_->StopLanHttpServer();
                                 UpdateHttpServerSettingsItem(sr, false);
                                 UpdateStatusBarForUi();
                                 if (wifi_connected_.load(std::memory_order_acquire) ||
                                     WifiManager::GetInstance().IsConnected()) {
                                     ArmSyncSleepTimer();
                                 }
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
                             if (started && sleep_timer_ != nullptr) {
                                 esp_timer_stop(sleep_timer_);
                                 ESP_LOGI(kTag, "Sync sleep timer paused while LAN HTTP server is running");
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
    if (esp_reset_reason() == ESP_RST_DEEPSLEEP) {
        ESP_LOGI(kTag, "Wake from deep sleep: flash activity LED and refresh UI");
        board.FlashActivityLed();
        if (rawdraw_ui_manager_) {
            rawdraw_ui_manager_->RequestActivePageRefresh();
        }
    }

    // Set up WiFi status callback to update StatusBar
    board.SetNetworkEventCallback([this](NetworkEvent event, const std::string& data) {
        switch (event) {
            case NetworkEvent::Connected:
                ESP_LOGI(kTag, "WiFi connected: %s", data.c_str());
                wifi_connected_.store(true, std::memory_order_release);
                // The device spends most of its time idle between short NAS
                // requests. MAX_MODEM keeps the association alive while
                // allowing the radio to sleep between access-point beacons.
                Board::GetInstance().SetPowerSaveLevel(PowerSaveLevel::LOW_POWER);
                StartSntpClockSyncOnce();
                if (rawdraw_ui_manager_) {
                    const std::string ip = data.empty() ? WifiManager::GetInstance().GetIpAddress() : data;
                    if (auto* sr = rawdraw_ui_manager_->GetSettingsRenderer()) {
                        // Keep the transfer server opt-in. It is still available
                        // from Settings, but no longer keeps WiFi and the HTTP
                        // task active after every reconnect or reboot.
                        UpdateHttpServerSettingsItem(sr,
                                                     rawdraw_ui_manager_->IsLanHttpServerRunning(),
                                                     "");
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
                if (epaper_sync_is_configured() && !epaper_sync_is_running()) {
                    ESP_LOGI(kTag, "WiFi connected, starting NAS e-paper sync");
                    epaper_sync_start();
                }
                // Load schedule data in the background but stay on the current
                // page — boot lands on home and the user navigates explicitly.
                RequestScheduleSync();
                ArmSyncSleepTimer();
                break;
            case NetworkEvent::Disconnected:
                ESP_LOGI(kTag, "WiFi disconnected");
                wifi_connected_.store(false, std::memory_order_release);
                if (rawdraw_ui_manager_ && rawdraw_ui_manager_->IsLanHttpServerRunning()) {
                    rawdraw_ui_manager_->StopLanHttpServer();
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

    // Start network (non-blocking, WiFi connects asynchronously)
    board.RequestNetwork();

    SetDeviceState(kDeviceStateIdle);
}

void Application::OnUpClick() {
    ESP_LOGI(kTag, "UP click");
    Board::GetInstance().FlashActivityLed();
    if (rawdraw_ui_manager_) {
        rawdraw_ui_manager_->HandleInput(rawdraw::ButtonEvent{rawdraw::ButtonEvent::kUpClick});
    }
}

void Application::OnDownClick() {
    ESP_LOGI(kTag, "DOWN click");
    Board::GetInstance().FlashActivityLed();
    if (rawdraw_ui_manager_) {
        rawdraw_ui_manager_->HandleInput(rawdraw::ButtonEvent{rawdraw::ButtonEvent::kDownClick});
    }
}

void Application::OnUpLongPress() {
    ESP_LOGI(kTag, "UP long press");
    Board::GetInstance().FlashActivityLed();
    if (!rawdraw_ui_manager_) {
        return;
    }
    if (rawdraw_ui_manager_->IsQuickSwitchOpen()) {
        rawdraw_ui_manager_->HandleInput(rawdraw::ButtonEvent{rawdraw::ButtonEvent::kUpLongPress});
        return;
    }
    if (rawdraw_ui_manager_->GetCurrentPage() != ui::RawDrawPageId::Home) {
        ESP_LOGI(kTag, "UP long press - back to home");
        rawdraw_ui_manager_->SwitchPage(ui::RawDrawPageId::Home);
    } else {
        rawdraw_ui_manager_->RequestActivePageRefresh();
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
    Board::GetInstance().FlashActivityLed();
    if (rawdraw_ui_manager_) {
        rawdraw_ui_manager_->HandleInput(rawdraw::ButtonEvent{rawdraw::ButtonEvent::kBootClick});
    }
}

void Application::OnBootDoubleClick() {
    ESP_LOGI(kTag, "BOOT double click");
    if (rawdraw_ui_manager_) {
        rawdraw_ui_manager_->HandleInput(rawdraw::ButtonEvent{rawdraw::ButtonEvent::kBootDoubleClick});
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
    if (rawdraw_ui_manager_ &&
        rawdraw_ui_manager_->GetCurrentPage() == ui::RawDrawPageId::ScheduleOverview) {
        ESP_LOGI(kTag, "BOOT long press on schedule page → voice command");
        voice_command_execute_async();
        return;
    }
    if (rawdraw_ui_manager_) {
        rawdraw_ui_manager_->HandleInput(rawdraw::ButtonEvent{rawdraw::ButtonEvent::kBootLongPress});
    }
}

void Application::NoteButtonActivity() {
    Board::GetInstance().FlashActivityLed();
    if (rawdraw_ui_manager_) {
        rawdraw_ui_manager_->RequestActivePageRefresh();
    }
}

void Application::EnterWifiConfigMode() {
    if (rawdraw_ui_manager_ && rawdraw_ui_manager_->IsLanHttpServerRunning()) {
        rawdraw_ui_manager_->StopLanHttpServer();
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
}

void Application::ArmSyncSleepTimer() {
    if (schedule_sync_is_configured()) {
        ESP_LOGI(kTag, "Sync sleep timer skipped: schedule mode uses refresh timer instead");
        return;
    }
    if (IsLocalHttpServiceRunning(rawdraw_ui_manager_.get())) {
        if (sleep_timer_ != nullptr) {
            esp_timer_stop(sleep_timer_);
        }
        ESP_LOGI(kTag, "Sync sleep timer skipped while local HTTP transfer service is running");
        return;
    }
    if (rawdraw_ui_manager_ &&
        rawdraw_ui_manager_->GetGallerySlideshowIntervalMinutes() > 0) {
        if (sleep_timer_ != nullptr) {
            esp_timer_stop(sleep_timer_);
        }
        ESP_LOGI(kTag, "Sync sleep timer skipped while gallery slideshow is enabled");
        return;
    }

    Settings nvs(kSyncNamespace, false);
    const int interval_minutes = nvs.GetInt(kSyncIntervalKey, 30);
    if (interval_minutes <= 0) {
        ESP_LOGI(kTag, "Sync sleep interval: 关闭");
        return;
    }
    if (sleep_timer_ == nullptr) {
        esp_timer_create_args_t args = {};
        args.callback = [](void* arg) {
            static_cast<Application*>(arg)->EnterScheduledSleep();
        };
        args.arg = this;
        args.dispatch_method = ESP_TIMER_TASK;
        args.name = "app_sync_sleep";
        ESP_ERROR_CHECK(esp_timer_create(&args, &sleep_timer_));
    }
    esp_timer_stop(sleep_timer_);
    const int64_t delay_us = static_cast<int64_t>(interval_minutes) * 60 * 1000 * 1000;
    ESP_LOGI(kTag, "Sync sleep interval: %d minutes", interval_minutes);
    ESP_LOGI(kTag, "Scheduling sleep after sync interval: %d minutes", interval_minutes);
    ESP_ERROR_CHECK(esp_timer_start_once(sleep_timer_, delay_us));
}

void Application::EnterScheduledSleep() {
    if (IsLocalHttpServiceRunning(rawdraw_ui_manager_.get())) {
        ESP_LOGI(kTag, "Scheduled sleep skipped: local HTTP transfer service is running");
        ArmSyncSleepTimer();
        return;
    }
    if (rawdraw_ui_manager_ &&
        rawdraw_ui_manager_->GetGallerySlideshowIntervalMinutes() > 0) {
        ESP_LOGI(kTag, "Scheduled sleep skipped: gallery slideshow is enabled");
        ArmSyncSleepTimer();
        return;
    }

    ESP_LOGI(kTag, "Entering deep sleep after sync interval; BOOT wakes device");
    wifi_connected_.store(false, std::memory_order_release);
    esp_wifi_disconnect();
    esp_wifi_stop();
    esp_sleep_enable_ext0_wakeup(static_cast<gpio_num_t>(BOOT_BUTTON_GPIO), 0);
    esp_deep_sleep_start();
}

void Application::EnterManualSleep() {
    ESP_LOGI(kTag, "Entering manual deep sleep; stopping local services and WiFi");
    if (sleep_timer_ != nullptr) {
        esp_timer_stop(sleep_timer_);
    }
    if (rawdraw_ui_manager_ && rawdraw_ui_manager_->IsHttpServerRunning()) {
        rawdraw_ui_manager_->StopApTransferMode();
    }
    wifi_connected_.store(false, std::memory_order_release);
    esp_wifi_disconnect();
    esp_wifi_stop();
    UpdateStatusBarForUi();
    vTaskDelay(pdMS_TO_TICKS(300));
    esp_sleep_enable_ext0_wakeup(static_cast<gpio_num_t>(BOOT_BUTTON_GPIO), 0);
    esp_deep_sleep_start();
}

int Application::LoadScheduleForUi(bool* all_done) {
    if (all_done) *all_done = false;
    if (!schedule_sync_is_configured() || !rawdraw_ui_manager_) {
        return -1;
    }

    auto* manifest = static_cast<schedule_manifest_t*>(
        heap_caps_calloc(1, sizeof(schedule_manifest_t), MALLOC_CAP_SPIRAM));
    if (!manifest) {
        ESP_LOGE(kTag, "Schedule manifest allocation failed");
        return -1;
    }

    // Connection, manual retry and the periodic timer can all request a sync.
    static std::mutex load_mutex;
    std::unique_lock<std::mutex> load_lock(load_mutex, std::try_to_lock);
    if (!load_lock.owns_lock()) {
        free(manifest);
        return -1;
    }

    const int result = schedule_sync_fetch_manifest(manifest);
    const int task_count = result >= 0 ? manifest->task_count : -1;
    if (all_done && task_count > 0 && !manifest->read_only) {
        *all_done = manifest->current_task_index >= task_count;
    }
    auto* lcd = static_cast<CustomLcdDisplay*>(Board::GetInstance().GetDisplay());
    auto* display_mutex = lcd ? lcd->GetMutex() : nullptr;
    if (display_mutex) xSemaphoreTake(display_mutex, portMAX_DELAY);
    if (auto* overview = rawdraw_ui_manager_->GetScheduleOverviewRenderer()) {
        if (result >= 0) {
            overview->SetManifest(*manifest);
        } else {
            overview->SetSyncFailed(true);
        }
    }
    if (display_mutex) xSemaphoreGive(display_mutex);
    if (result >= 0 && task_count > 0) {
        PrefetchScheduleIllustrations();
    }
    if (rawdraw_ui_manager_->GetCurrentPage() == ui::RawDrawPageId::ScheduleOverview) {
        rawdraw_ui_manager_->RequestActivePageRefresh();
    }
    if (result >= 0) {
        if (task_count > 0) {
            ESP_LOGI(kTag, "Schedule loaded: %d tasks for %s", task_count, manifest->date);

            if (rawdraw_ui_manager_->GetCurrentPage() == ui::RawDrawPageId::ScheduleOverview) {
                AnnouncCurrentTaskTts();
            }
        } else {
            ESP_LOGI(kTag, "Schedule manifest contains no tasks");
        }

        const int refresh_secs = result == 1 && manifest->next_sync_seconds <= 0
            ? kEmptyScheduleRetrySeconds : manifest->next_sync_seconds;
        if (refresh_secs > 0) {
            ArmScheduleRefreshTimer(refresh_secs);
        }
    }
    free(manifest);
    return task_count;
}

void Application::PrefetchScheduleIllustrations() {
    if (!rawdraw_ui_manager_ || !schedule_sync_is_configured()) return;

    auto* snapshot = static_cast<schedule_manifest_t*>(
        heap_caps_calloc(1, sizeof(schedule_manifest_t), MALLOC_CAP_SPIRAM));
    auto* temp_buf = static_cast<uint8_t*>(
        heap_caps_calloc(1, SCHEDULE_ILLUS_LARGE_SIZE, MALLOC_CAP_SPIRAM));
    if (!snapshot || !temp_buf) {
        if (snapshot) free(snapshot);
        if (temp_buf) free(temp_buf);
        return;
    }

    bool large_loaded[SCHEDULE_MAX_TASKS] = {};
    bool small_loaded[SCHEDULE_MAX_TASKS] = {};

    auto* lcd = static_cast<CustomLcdDisplay*>(Board::GetInstance().GetDisplay());
    auto* display_mutex = lcd ? lcd->GetMutex() : nullptr;
    if (display_mutex) xSemaphoreTake(display_mutex, portMAX_DELAY);
    if (auto* overview = rawdraw_ui_manager_->GetScheduleOverviewRenderer()) {
        *snapshot = overview->GetManifest();
        for (int i = 0; i < snapshot->task_count; ++i) {
            large_loaded[i] = overview->HasLargeIllustration(i);
            small_loaded[i] = overview->HasSmallIllustration(i);
        }
    }
    if (display_mutex) xSemaphoreGive(display_mutex);

    if (snapshot->task_count <= 0) {
        free(snapshot);
        free(temp_buf);
        return;
    }

    auto fetch_one = [&](int idx, bool large) -> bool {
        if (idx < 0 || idx >= snapshot->task_count) return false;
        if (large ? large_loaded[idx] : small_loaded[idx]) return false;

        const auto& task = snapshot->tasks[idx];
        const char* illus_id = large ? task.illus_lg_id : task.illus_id;
        const char* sha = large ? task.illus_lg_sha : task.illus_sha;
        if (!illus_id[0] || (!sha[0] && !snapshot->read_only)) return false;

        const int w = large ? SCHEDULE_ILLUS_LARGE_W : SCHEDULE_ILLUS_SMALL_W;
        const int h = large ? SCHEDULE_ILLUS_LARGE_H : SCHEDULE_ILLUS_SMALL_H;
        const size_t size = large ? SCHEDULE_ILLUS_LARGE_SIZE : SCHEDULE_ILLUS_SMALL_SIZE;

        // Reuse an already-cached illustration with the same ID if present.
        bool copied_from_cache = false;
        for (int k = 0; k < snapshot->task_count; ++k) {
            if (large ? !large_loaded[k] : !small_loaded[k]) continue;
            const char* cached_id = large ? snapshot->tasks[k].illus_lg_id : snapshot->tasks[k].illus_id;
            if (strcmp(cached_id, illus_id) != 0) continue;

            if (display_mutex) xSemaphoreTake(display_mutex, portMAX_DELAY);
            if (auto* overview = rawdraw_ui_manager_->GetScheduleOverviewRenderer()) {
                const uint8_t* src = large ? overview->GetLargeIllustrationData(k)
                                           : overview->GetSmallIllustrationData(k);
                if (src) {
                    memcpy(temp_buf, src, size);
                    if (large) {
                        overview->SetLargeIllustration(idx, illus_id, temp_buf, size);
                    } else {
                        overview->SetSmallIllustration(idx, illus_id, temp_buf, size);
                    }
                    copied_from_cache = true;
                }
            }
            if (display_mutex) xSemaphoreGive(display_mutex);
            if (copied_from_cache) {
                if (large) large_loaded[idx] = true;
                else small_loaded[idx] = true;
                return true;
            }
        }

        if (schedule_sync_fetch_illustration(illus_id, w, h, temp_buf, static_cast<int>(size)) != 0) {
            return false;
        }

        if (display_mutex) xSemaphoreTake(display_mutex, portMAX_DELAY);
        if (auto* overview = rawdraw_ui_manager_->GetScheduleOverviewRenderer()) {
            if (large) {
                overview->SetLargeIllustration(idx, illus_id, temp_buf, size);
            } else {
                overview->SetSmallIllustration(idx, illus_id, temp_buf, size);
            }
        }
        if (display_mutex) xSemaphoreGive(display_mutex);

        if (large) large_loaded[idx] = true;
        else small_loaded[idx] = true;
        return true;
    };

    const int cur = snapshot->current_task_index;
    bool visible_updated = false;
    if (cur >= 0 && cur < snapshot->task_count) {
        visible_updated |= fetch_one(cur, true);
    }
    int upcoming_fetched = 0;
    for (int i = cur + 1; i < snapshot->task_count && upcoming_fetched < 3; ++i) {
        if (strcmp(snapshot->tasks[i].status, "done") == 0) continue;
        visible_updated |= fetch_one(i, false);
        ++upcoming_fetched;
    }

    if (visible_updated &&
        rawdraw_ui_manager_->GetCurrentPage() == ui::RawDrawPageId::ScheduleOverview) {
        rawdraw_ui_manager_->RequestActivePageRefresh();
    }

    for (int i = 0; i < snapshot->task_count; ++i) {
        fetch_one(i, true);
        fetch_one(i, false);
    }

    free(snapshot);
    free(temp_buf);
}

void Application::RequestScheduleSync(bool allow_all_done_sleep) {
    if (allow_all_done_sleep) {
        schedule_sync_allow_sleep_.store(true, std::memory_order_release);
    }
    if (!schedule_sync_is_configured() || !WifiManager::GetInstance().IsConnected() ||
        schedule_sync_requested_.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    if (xTaskCreate([](void* arg) {
            auto* app = static_cast<Application*>(arg);
            bool all_done = false;
            const int task_count = app->LoadScheduleForUi(&all_done);
            const bool sleep_if_done =
                app->schedule_sync_allow_sleep_.exchange(false, std::memory_order_acq_rel);
            app->schedule_sync_requested_.store(false, std::memory_order_release);
            if (sleep_if_done && task_count > 0 && all_done && app->rawdraw_ui_manager_) {
                ESP_LOGI(kTag, "All tasks done for today, entering deep sleep");
                esp_wifi_disconnect();
                esp_wifi_stop();
                esp_sleep_enable_ext0_wakeup(static_cast<gpio_num_t>(BOOT_BUTTON_GPIO), 0);
                esp_deep_sleep_start();
            }
            vTaskDelete(nullptr);
        }, "schedule_sync", 8192, this, 3, nullptr) != pdPASS) {
        schedule_sync_allow_sleep_.store(false, std::memory_order_release);
        schedule_sync_requested_.store(false, std::memory_order_release);
        ESP_LOGE(kTag, "Could not start schedule sync task");
    }
}

void Application::AnnouncCurrentTaskTts() {
    if (!tts_announcer_is_configured() || !rawdraw_ui_manager_) return;
    auto* overview = rawdraw_ui_manager_->GetScheduleOverviewRenderer();
    if (!overview) return;
    char tts_text[128] = {};
    auto* lcd = static_cast<CustomLcdDisplay*>(Board::GetInstance().GetDisplay());
    auto* display_mutex = lcd ? lcd->GetMutex() : nullptr;
    if (display_mutex) xSemaphoreTake(display_mutex, portMAX_DELAY);
    const auto& manifest = overview->GetManifest();
    const int index = manifest.current_task_index;
    static int last_announced_id = -1;
    if (!manifest.read_only && index >= 0 && index < manifest.task_count &&
        manifest.tasks[index].id != last_announced_id) {
        last_announced_id = manifest.tasks[index].id;
        snprintf(tts_text, sizeof(tts_text), "%s，现在是%s时间",
                 manifest.child_name, manifest.tasks[index].name);
    }
    if (display_mutex) xSemaphoreGive(display_mutex);
    if (tts_text[0]) tts_announce_async(tts_text);
}

void Application::ArmScheduleRefreshTimer(int seconds) {
    if (seconds <= 0) return;

    if (schedule_refresh_timer_ == nullptr) {
        esp_timer_create_args_t args = {};
        args.callback = [](void* arg) {
            auto* app = static_cast<Application*>(arg);
            ESP_LOGI(kTag, "Schedule refresh timer fired, requesting background sync");
            app->RequestScheduleSync(true);
        };
        args.arg = this;
        args.dispatch_method = ESP_TIMER_TASK;
        args.name = "schedule_refresh";
        ESP_ERROR_CHECK(esp_timer_create(&args, &schedule_refresh_timer_));
    }
    esp_timer_stop(schedule_refresh_timer_);
    int64_t delay_us = static_cast<int64_t>(seconds) * 1000000LL;
    ESP_LOGI(kTag, "Schedule refresh in %d seconds", seconds);
    ESP_ERROR_CHECK(esp_timer_start_once(schedule_refresh_timer_, delay_us));
}

void Application::AdvanceScheduleTask() {
    if (!schedule_sync_is_configured() || !WifiManager::GetInstance().IsConnected() ||
        schedule_advance_requested_.exchange(true, std::memory_order_acq_rel)) {
        return;
    }

    if (xTaskCreate([](void* arg) {
            auto* app = static_cast<Application*>(arg);
            ESP_LOGI(kTag, "Manual advance: calling NAS /advance");
            if (schedule_sync_advance() != 0) {
                ESP_LOGW(kTag, "Advance request failed");
            } else {
                app->LoadScheduleForUi();
            }
            app->schedule_advance_requested_.store(false, std::memory_order_release);
            vTaskDelete(nullptr);
        }, "schedule_adv", 8192, this, 3, nullptr) != pdPASS) {
        schedule_advance_requested_.store(false, std::memory_order_release);
        ESP_LOGE(kTag, "Could not start schedule advance task");
    }
}

void Application::Run() {
    while (true) {
        if (rawdraw_ui_manager_) {
            rawdraw_ui_manager_->PumpClockRefresh();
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
    if (!board.GetBatteryLevel(battery_level, charging, discharging)) {
        battery_level = -1;
    }

    if (rawdraw_ui_manager_) {
        const bool wifi_connected = wifi_connected_.load(std::memory_order_acquire);
        const bool http_server_running = rawdraw_ui_manager_->IsHttpServerRunning();
        ui::RawDrawStatusBarData prev = rawdraw_ui_manager_->GetStatusBarData();
        ui::RawDrawStatusBarData data = prev;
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
        bool changed = prev.wifi_connected != data.wifi_connected ||
                       prev.server_connected != data.server_connected ||
                       prev.battery_level != data.battery_level ||
                       prev.page_title != data.page_title;
        if (changed) {
            rawdraw_ui_manager_->RequestActivePageRefresh();
        }
    }
    return;
}
