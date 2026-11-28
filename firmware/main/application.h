#ifndef _APPLICATION_H_
#define _APPLICATION_H_

#include <atomic>
#include <functional>
#include <memory>
#include <string_view>

#include "audio_service.h"
#include "device_state.h"

namespace ui {
class RawDrawUiManager;
}

namespace ink {
struct WeatherData;
}

class Application {
public:
    static Application& GetInstance() {
        static Application instance;
        return instance;
    }

    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    void Initialize();
    void Run();

    DeviceState GetDeviceState() const { return state_.load(std::memory_order_acquire); }
    bool SetDeviceState(DeviceState state);

    void Schedule(std::function<void()>&& callback);
    void PlaySound(const std::string_view& sound);
    void PlaySound(const std::string_view& sound, int duration_ms);
    void MuteSound();
    void StopSound();
    bool CanEnterSleepMode() const;

    AudioService& GetAudioService() { return audio_service_; }
    ui::RawDrawUiManager* GetRawDrawUiManager() { return rawdraw_ui_manager_.get(); }
    void UpdateStatusBarForUi(bool request_panel_refresh = true);
    /**
     * @brief Fetch weather if Wi-Fi is up and the cache is stale (or always when force)
     * @return true if a fetch task was started
     */
    bool StartWeatherFetch(bool force);
    void OnSntpSynced();
    void OnUpClick();
    void OnUpDoubleClick();
    void OnDownClick();
    void OnUpLongPress();
    void OnDownLongPress();
    void SetUpKeyHeld(bool held);
    void SetDownKeyHeld(bool held);
    void OnWifiConfigComboLongPress();
    void OnBootClick();
    void OnBootDoubleClick();
    void OnBootLongPress();
    void AdvanceScheduleTask();
    int LoadScheduleForUi(bool* all_done = nullptr);
    void RequestScheduleSync(bool allow_all_done_sleep = false);
    void AnnouncCurrentTaskTts(bool force = false);
    bool SpeakText(const std::string& text);
    void StopSpeech();
    void EnterWifiConfigMode();

private:
    Application();
    ~Application();

    std::atomic<DeviceState> state_{kDeviceStateUnknown};
    std::atomic<bool> wifi_connected_{false};
    std::atomic<bool> schedule_sync_requested_{false};
    std::atomic<bool> schedule_sync_allow_sleep_{false};
    std::atomic<bool> schedule_all_done_sleep_{false};
    std::atomic<int64_t> schedule_refresh_at_us_{0};
    std::atomic<bool> schedule_wake_waiting_{false};
    std::atomic<bool> schedule_advance_requested_{false};
    std::atomic<bool> epaper_sleep_requested_{false};
    std::atomic<int> epaper_sleep_seconds_{0};
    AudioService audio_service_;
    std::unique_ptr<ui::RawDrawUiManager> rawdraw_ui_manager_;
    esp_timer_handle_t schedule_refresh_timer_ = nullptr;
    std::atomic<int64_t> last_activity_us_{0};

    // Weather announcements
    std::atomic<bool> speak_after_fetch_{false};   // weather page entered, speak when the fetch lands
    std::atomic<bool> page_speech_{false};         // current speech came from entering the page
    std::atomic<bool> broadcast_pending_{false};   // daily announcement waiting for fresh data
    std::atomic<bool> resleep_pending_{false};     // timer wake: go back to sleep once spoken
    std::atomic<bool> sntp_synced_{false};
    std::atomic<bool> user_active_{false};
    std::atomic<bool> up_key_held_{false};
    std::atomic<bool> down_key_held_{false};
    std::atomic<bool> volume_repeat_active_{false};
    std::atomic<bool> volume_repeat_cancel_{false};
    std::atomic<int> volume_repeat_delta_{0};
    std::atomic<bool> volume_step_defer_start_{false};
    std::atomic<bool> volume_step_wait_refresh_{false};
    std::atomic<int> volume_step_gates_{0};
    bool woke_for_broadcast_ = false;
    bool woke_for_refresh_ = false;                // timer wake for the day/night weather refresh
    bool woke_for_calendar_ = false;               // timer wake to redraw the calendar page
    bool defer_wake_refresh_ = false;              // button wake: paint only after Wi-Fi or its timeout
    bool refresh_link_resolved_ = false;           // scheduled refresh already chose cache or a fetch
    bool refresh_wait_clock_ = false;              // scheduled refresh is online but waiting for the clock
    bool weather_wait_clock_ = false;              // button wake on the weather page is waiting for the clock
    bool broadcast_wait_link_ = false;             // announcement is due and still waiting for Wi-Fi or the clock
    bool wake_refresh_cancelled_ = false;          // user left the deferred wake; don't paint again on connect
    std::atomic<bool> wake_resolve_busy_{false};
    int last_refresh_check_minute_ = -1;
    int64_t broadcast_started_us_ = 0;
    int64_t resleep_ready_us_ = 0;
    int last_broadcast_check_minute_ = -1;

    void SetupInkWeather();
    void SetupWeatherSettingsItems();
    void OnWeatherPageSwitched(bool entered);
    void OnWeatherFetched(bool ok, const ink::WeatherData& data);
    bool SpeakWeather(const ink::WeatherData& data);
    bool SpeakCachedWeather();
    void CheckDailyBroadcast();
    void TriggerDailyBroadcast(int today);
    void FinishBroadcast();
    void CheckWakeLink();
    bool WakeLinkUp() const;
    void ResolveButtonWake(bool connected);
    void ResolveRefreshWake(bool connected);
    /** @brief Paint a fresh cache, or the existing empty-state text. Returns false while the clock is invalid. */
    bool PresentCachedWeather(bool request_refresh);
    void DecideBroadcast(bool connected);
    void TryFinishBroadcastLink();
    /**
     * @brief Arm the ESP32 RC timer for the next wall-clock wake
     * @param programmed_s if non-null, receives the RC-timer seconds actually programmed
     * @return wall-clock seconds until the intended wake, 0 if none was armed
     */
    uint32_t ArmTimerWakeup(uint32_t* programmed_s = nullptr);
    /** @brief Long-press UP/DOWN on a selected settings Slider; false if not applicable */
    bool AdjustSettingsSlider(int delta, bool* changed = nullptr, bool request_refresh = true);
    void PlayVolumePreview(int volume, std::function<void()> on_done = {});
    bool BeginVolumeRepeat(int delta);
    void RunVolumeStep();
    void OnVolumeRepeatRefreshIdle();
    void OnVolumePreviewDone();
    void NoteVolumeStepGate(int bit);
    void TryContinueVolumeStep();
    bool VolumeRepeatStillHeld() const;
    void CheckWeatherRefresh();
    void MarkUserActivity();
    /** @brief Deep sleep after kIdleSleepUs without input, except on pages that stay awake */
    void CheckIdleSleep();
    bool IsSleepBlockedByPage() const;
    bool IsBusyForSleep();
    void WaitForDisplayRefreshIdle();
    void EnterManualSleep(int override_wake_sec = 0);
    void ArmScheduleRefreshTimer(int seconds);
    void PrefetchScheduleIllustrations();
    void NoteButtonActivity();
};

#endif  // _APPLICATION_H_
