/*
 * Host regression test:
 *   c++ -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined \
 *     -I main/common tests/slideshow_sleep_test.cc \
 *     -o /tmp/slideshow_sleep_test && /tmp/slideshow_sleep_test
 */

#include "slideshow_sleep_policy.h"

#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>

using namespace slideshow_policy;

namespace {

void TestRtcStateSaveRestore() {
    RtcSlideshowState rtc = {};
    assert(!IsRtcStateValid(rtc));

    // Uninitialized RTC state should not restore.
    const auto invalid = RestoreRtcSlideshowState(rtc, 5);
    assert(!invalid.valid);

    // Save memory card mode at index 2 with 5-minute slideshow.
    SaveRtcSlideshowState(rtc, 2, GalleryViewMode::kMemoryCard, 5);
    assert(IsRtcStateValid(rtc));
    assert(rtc.selected_photo_index == 2);
    assert(rtc.slideshow_interval_min == 5);
    assert(rtc.minutes_since_sync == 0);
    assert(rtc.slideshow_wake_count == 0);

    const auto restored_card = RestoreRtcSlideshowState(rtc, 5);
    assert(restored_card.valid);
    assert(restored_card.selected_photo_index == 2);
    assert(restored_card.mode == GalleryViewMode::kMemoryCard);

    // Save fullscreen mode and verify clamping if photos were deleted.
    SaveRtcSlideshowState(rtc, 7, GalleryViewMode::kFullscreen, 10);
    const auto clamped = RestoreRtcSlideshowState(rtc, 3);
    assert(clamped.valid);
    assert(clamped.selected_photo_index == 2);
    assert(clamped.mode == GalleryViewMode::kFullscreen);

    // Empty gallery clamps cleanly to index 0.
    const auto empty = RestoreRtcSlideshowState(rtc, 0);
    assert(empty.valid);
    assert(empty.selected_photo_index == 0);
}

void TestSleepSchedulePolicy() {
    // Default out-of-box: slide_min=5, >=2 photos, LAN HTTP server off, on battery.
    SleepScheduleInput input;
    input.http_server_running = false;
    input.wifi_config_mode = false;
    input.charging_blocks_sleep = false;
    input.slideshow_interval_min = 5;
    input.photo_count = 4;
    input.sync_interval_min = 30;

    auto d = ComputeSleepSchedule(input);
    assert(d.allow_scheduled_sleep);
    assert(d.idle_timeout_ms == kInteractiveIdleSleepTimeoutMs);
    assert(d.enable_timer_wakeup);
    assert(d.timer_wakeup_us == 5ULL * 60ULL * 1000000ULL);

    // 10-minute and 30-minute slideshow intervals.
    input.slideshow_interval_min = 10;
    d = ComputeSleepSchedule(input);
    assert(d.allow_scheduled_sleep && d.enable_timer_wakeup);
    assert(d.timer_wakeup_us == 10ULL * 60ULL * 1000000ULL);

    input.slideshow_interval_min = 30;
    d = ComputeSleepSchedule(input);
    assert(d.allow_scheduled_sleep && d.enable_timer_wakeup);
    assert(d.timer_wakeup_us == 30ULL * 60ULL * 1000000ULL);

    // Fewer than 2 photos: still allows deep sleep, but skips timer wakeup.
    input.slideshow_interval_min = 5;
    input.photo_count = 1;
    d = ComputeSleepSchedule(input);
    assert(d.allow_scheduled_sleep);
    assert(!d.enable_timer_wakeup);
    assert(d.timer_wakeup_us == 0);

    // Slideshow disabled (0): falls back to sync_interval without timer wakeup.
    input.slideshow_interval_min = 0;
    input.photo_count = 4;
    input.sync_interval_min = 30;
    d = ComputeSleepSchedule(input);
    assert(d.allow_scheduled_sleep);
    assert(d.idle_timeout_ms == 30LL * 60LL * 1000LL);
    assert(!d.enable_timer_wakeup);

    // Both slideshow and sync disabled: no scheduled sleep.
    input.sync_interval_min = 0;
    d = ComputeSleepSchedule(input);
    assert(!d.allow_scheduled_sleep);

    // LAN HTTP server running blocks scheduled sleep.
    input.slideshow_interval_min = 5;
    input.http_server_running = true;
    d = ComputeSleepSchedule(input);
    assert(!d.allow_scheduled_sleep);

    // Wi-Fi config mode blocks scheduled sleep.
    input.http_server_running = false;
    input.wifi_config_mode = true;
    d = ComputeSleepSchedule(input);
    assert(!d.allow_scheduled_sleep);

    // Charging blocks scheduled sleep when CHARGE_GPIO_AFFECT_SLEEP is enabled.
    input.wifi_config_mode = false;
    input.charging_blocks_sleep = true;
    d = ComputeSleepSchedule(input);
    assert(!d.allow_scheduled_sleep);
}

void TestWakeActionEvaluation() {
    RtcSlideshowState rtc = {};
    SaveRtcSlideshowState(rtc, 1, GalleryViewMode::kMemoryCard, 5);

    // Cold boot: starts Wi-Fi, does not restore RTC or auto-advance slideshow.
    WakeActionInput cold;
    cold.is_deep_sleep_wake = false;
    cold.sync_interval_min = 30;
    cold.slideshow_interval_min = 5;
    auto w = EvaluateWakeAction(cold, rtc);
    assert(!w.restore_rtc_gallery_state);
    assert(!w.advance_slideshow_on_boot);
    assert(w.start_wifi_on_boot);
    assert(!w.return_to_deep_sleep_after_refresh);

    // Timer wakes 1..5 (5..25 min elapsed < 30 min sync_interval):
    // restore RTC, advance photo, skip Wi-Fi, return to deep sleep.
    WakeActionInput timer_wake;
    timer_wake.is_deep_sleep_wake = true;
    timer_wake.is_timer_wake = true;
    timer_wake.sync_interval_min = 30;
    timer_wake.slideshow_interval_min = 5;

    for (int cycle = 1; cycle <= 5; ++cycle) {
        w = EvaluateWakeAction(timer_wake, rtc);
        assert(w.restore_rtc_gallery_state);
        assert(w.advance_slideshow_on_boot);
        assert(!w.sync_due);
        assert(!w.start_wifi_on_boot);
        assert(w.return_to_deep_sleep_after_refresh);
        assert(rtc.minutes_since_sync == cycle * 5);
        assert(rtc.slideshow_wake_count == static_cast<uint32_t>(cycle));
    }

    // Timer wake 6 (30 min elapsed == 30 min sync_interval):
    // sync is due -> start Wi-Fi and reset minutes_since_sync.
    w = EvaluateWakeAction(timer_wake, rtc);
    assert(w.restore_rtc_gallery_state);
    assert(w.advance_slideshow_on_boot);
    assert(w.sync_due);
    assert(w.start_wifi_on_boot);
    assert(!w.return_to_deep_sleep_after_refresh);
    assert(rtc.minutes_since_sync == 0);
    assert(rtc.slideshow_wake_count == 6);

    // Interactive EXT0 wake (BOOT_BUTTON_GPIO):
    // restores RTC state, does not advance photo, starts Wi-Fi, stays awake for interaction.
    rtc.minutes_since_sync = 15;
    WakeActionInput ext0_wake;
    ext0_wake.is_deep_sleep_wake = true;
    ext0_wake.is_ext0_wake = true;
    ext0_wake.sync_interval_min = 30;
    ext0_wake.slideshow_interval_min = 5;
    w = EvaluateWakeAction(ext0_wake, rtc);
    assert(w.restore_rtc_gallery_state);
    assert(!w.advance_slideshow_on_boot);
    assert(w.start_wifi_on_boot);
    assert(!w.return_to_deep_sleep_after_refresh);
    assert(rtc.minutes_since_sync == 0);
}

void TestLanHttpIdleTimeout() {
    const int64_t t0 = 10'000'000LL;  // 10s
    assert(!IsLanHttpServerIdleExpired(0, t0));
    assert(!IsLanHttpServerIdleExpired(t0, t0 + (kLanHttpIdleTimeoutMs - 1) * 1000LL));
    assert(IsLanHttpServerIdleExpired(t0, t0 + kLanHttpIdleTimeoutMs * 1000LL));
    assert(IsLanHttpServerIdleExpired(t0, t0 + (kLanHttpIdleTimeoutMs + 5000) * 1000LL));
}

void TestSlideshowEligibility() {
    // Works in both kMemoryCardMode and kFullscreenMode (no mode gate).
    assert(CanAdvanceGallerySlideshow(true, false, 2));
    assert(CanAdvanceGallerySlideshow(true, false, 10));
    // Blocked when delete dialog is open, not on gallery page, or < 2 photos.
    assert(!CanAdvanceGallerySlideshow(true, true, 5));
    assert(!CanAdvanceGallerySlideshow(false, false, 5));
    assert(!CanAdvanceGallerySlideshow(true, false, 1));
    assert(!CanAdvanceGallerySlideshow(true, false, 0));
}

void TestStatusBarClockOmission() {
    const int width = 400;
    const int padding = 12;
    const int clock_w = 32;

    const int right_with_clock = ComputeStatusBarRightX(width, padding, 80, false, true, clock_w);
    const int right_without_clock = ComputeStatusBarRightX(width, padding, 80, false, false, clock_w);

    // Omitting the frozen clock reclaims exactly clock_w + 6 = 38px for the title.
    assert(right_without_clock - right_with_clock == clock_w + 6);

    // Without battery icon, right_x reaches width - padding cleanly.
    const int right_no_battery = ComputeStatusBarRightX(width, padding, -1, false, false, clock_w);
    assert(right_no_battery == width - padding);
}

}  // namespace

int main() {
    TestRtcStateSaveRestore();
    TestSleepSchedulePolicy();
    TestWakeActionEvaluation();
    TestLanHttpIdleTimeout();
    TestSlideshowEligibility();
    TestStatusBarClockOmission();
    std::cout << "All slideshow/deep-sleep/status-bar policy tests passed\n";
    return 0;
}
