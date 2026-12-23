#ifndef COMMON_SLIDESHOW_SLEEP_POLICY_H
#define COMMON_SLIDESHOW_SLEEP_POLICY_H

#include <algorithm>
#include <cstdint>

namespace slideshow_policy {

constexpr uint32_t kRtcSlideshowMagic = 0x59494E4BU;  // "YINK"
constexpr int64_t kInteractiveIdleSleepTimeoutMs = 60LL * 1000LL;  // 60s interactive window
constexpr int64_t kLanHttpIdleTimeoutMs = 5LL * 60LL * 1000LL;     // 5min LAN HTTP inactivity timeout

enum class GalleryViewMode : uint8_t {
    kMemoryCard = 0,
    kFullscreen = 1,
};

// POD struct suitable for ESP32 RTC_DATA_ATTR retention across deep sleep.
struct RtcSlideshowState {
    uint32_t magic;
    int32_t selected_photo_index;
    uint8_t gallery_mode;
    uint8_t valid;
    uint16_t reserved;
    int32_t slideshow_interval_min;
    int32_t minutes_since_sync;
    uint32_t slideshow_wake_count;
};

struct RestoredGalleryState {
    bool valid = false;
    int selected_photo_index = 0;
    GalleryViewMode mode = GalleryViewMode::kMemoryCard;
};

struct SleepScheduleInput {
    bool http_server_running = false;
    bool wifi_config_mode = false;
    bool charging_blocks_sleep = false;
    int slideshow_interval_min = 0;
    int photo_count = 0;
    int sync_interval_min = 30;
};

struct SleepScheduleDecision {
    bool allow_scheduled_sleep = false;
    int64_t idle_timeout_ms = 0;
    bool enable_timer_wakeup = false;
    uint64_t timer_wakeup_us = 0;
};

struct WakeActionInput {
    bool is_deep_sleep_wake = false;
    bool is_timer_wake = false;
    bool is_ext0_wake = false;
    int sync_interval_min = 30;
    int slideshow_interval_min = 0;
};

struct WakeActionDecision {
    bool restore_rtc_gallery_state = false;
    bool advance_slideshow_on_boot = false;
    bool start_wifi_on_boot = true;
    bool sync_due = false;
    bool return_to_deep_sleep_after_refresh = false;
};

inline bool IsRtcStateValid(const RtcSlideshowState& state) {
    return state.magic == kRtcSlideshowMagic && state.valid == 1;
}

inline void SaveRtcSlideshowState(RtcSlideshowState& state,
                                  int selected_photo_index,
                                  GalleryViewMode mode,
                                  int slideshow_interval_min) {
    if (!IsRtcStateValid(state)) {
        state.minutes_since_sync = 0;
        state.slideshow_wake_count = 0;
    }
    state.magic = kRtcSlideshowMagic;
    state.selected_photo_index = std::max(0, selected_photo_index);
    state.gallery_mode = static_cast<uint8_t>(mode);
    state.valid = 1;
    state.reserved = 0;
    state.slideshow_interval_min = std::max(0, slideshow_interval_min);
}

inline RestoredGalleryState RestoreRtcSlideshowState(const RtcSlideshowState& state,
                                                     int photo_count) {
    RestoredGalleryState result;
    if (!IsRtcStateValid(state)) {
        return result;
    }
    result.valid = true;
    if (photo_count > 0) {
        result.selected_photo_index = std::max(0, std::min(static_cast<int>(state.selected_photo_index),
                                                           photo_count - 1));
    } else {
        result.selected_photo_index = 0;
    }
    result.mode = (state.gallery_mode == static_cast<uint8_t>(GalleryViewMode::kFullscreen))
        ? GalleryViewMode::kFullscreen
        : GalleryViewMode::kMemoryCard;
    return result;
}

inline SleepScheduleDecision ComputeSleepSchedule(const SleepScheduleInput& input) {
    SleepScheduleDecision decision;
    if (input.http_server_running || input.wifi_config_mode || input.charging_blocks_sleep) {
        return decision;
    }

    if (input.slideshow_interval_min > 0) {
        decision.allow_scheduled_sleep = true;
        decision.idle_timeout_ms = kInteractiveIdleSleepTimeoutMs;
        if (input.photo_count >= 2) {
            decision.enable_timer_wakeup = true;
            decision.timer_wakeup_us =
                static_cast<uint64_t>(input.slideshow_interval_min) * 60ULL * 1000000ULL;
        }
        return decision;
    }

    if (input.sync_interval_min > 0) {
        decision.allow_scheduled_sleep = true;
        decision.idle_timeout_ms = static_cast<int64_t>(input.sync_interval_min) * 60LL * 1000LL;
        decision.enable_timer_wakeup = false;
        decision.timer_wakeup_us = 0;
    }
    return decision;
}

inline WakeActionDecision EvaluateWakeAction(const WakeActionInput& input,
                                             RtcSlideshowState& rtc_state) {
    WakeActionDecision decision;
    if (!input.is_deep_sleep_wake) {
        if (IsRtcStateValid(rtc_state)) {
            rtc_state.minutes_since_sync = 0;
        }
        decision.restore_rtc_gallery_state = false;
        decision.advance_slideshow_on_boot = false;
        decision.start_wifi_on_boot = true;
        decision.sync_due = false;
        decision.return_to_deep_sleep_after_refresh = false;
        return decision;
    }

    decision.restore_rtc_gallery_state = IsRtcStateValid(rtc_state);

    if (input.is_timer_wake) {
        const int elapsed_min = (IsRtcStateValid(rtc_state) && rtc_state.slideshow_interval_min > 0)
            ? rtc_state.slideshow_interval_min
            : std::max(0, input.slideshow_interval_min);
        if (IsRtcStateValid(rtc_state)) {
            rtc_state.minutes_since_sync += elapsed_min;
            rtc_state.slideshow_wake_count += 1;
        }
        const bool sync_due = input.sync_interval_min > 0 &&
                              IsRtcStateValid(rtc_state) &&
                              rtc_state.minutes_since_sync >= input.sync_interval_min;
        decision.advance_slideshow_on_boot = true;
        decision.sync_due = sync_due;
        decision.start_wifi_on_boot = sync_due;
        decision.return_to_deep_sleep_after_refresh = !sync_due;
        if (sync_due && IsRtcStateValid(rtc_state)) {
            rtc_state.minutes_since_sync = 0;
        }
        return decision;
    }

    // Interactive deep-sleep wake (e.g., ESP_SLEEP_WAKEUP_EXT0 on BOOT_BUTTON_GPIO)
    if (IsRtcStateValid(rtc_state)) {
        rtc_state.minutes_since_sync = 0;
    }
    decision.advance_slideshow_on_boot = false;
    decision.start_wifi_on_boot = true;
    decision.sync_due = false;
    decision.return_to_deep_sleep_after_refresh = false;
    return decision;
}

inline bool IsLanHttpServerIdleExpired(int64_t last_activity_us,
                                       int64_t now_us,
                                       int64_t timeout_ms = kLanHttpIdleTimeoutMs) {
    if (timeout_ms <= 0 || last_activity_us <= 0 || now_us < last_activity_us) {
        return false;
    }
    return (now_us - last_activity_us) >= (timeout_ms * 1000LL);
}

inline bool CanAdvanceGallerySlideshow(bool is_gallery_page,
                                       bool is_delete_dialog_open,
                                       int photo_count) {
    return is_gallery_page && !is_delete_dialog_open && photo_count >= 2;
}

inline int ComputeStatusBarRightX(int width,
                                  int padding,
                                  int battery_level,
                                  bool battery_vertical,
                                  bool enable_minute_clock_refresh,
                                  int clock_width) {
    constexpr int kBatterySlotW = 30;
    int right_x = width - padding;
    if (battery_level >= 0) {
        const int battery_w = battery_vertical ? 9 : 26;
        const int battery_x = width - padding - kBatterySlotW + (kBatterySlotW - battery_w);
        right_x = battery_x - 8;
    }
    if (enable_minute_clock_refresh) {
        right_x = right_x - clock_width - 6;
    }
    return right_x;
}

}  // namespace slideshow_policy

#endif  // COMMON_SLIDESHOW_SLEEP_POLICY_H
