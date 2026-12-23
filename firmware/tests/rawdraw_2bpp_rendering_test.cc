/*
 * Host regression tests for 2bpp rendering, ApTransferRenderer, and refresh state.
 * Build & run from firmware/:
 *   c++ -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined \
 *     -I tests/stubs -I main -I main/rawdraw \
 *     tests/rawdraw_2bpp_rendering_test.cc \
 *     main/rawdraw/rawdraw.cc main/rawdraw/theme.cc main/rawdraw/layout_utils.cc \
 *     main/ui/renderers/rawdraw/ap_transfer_renderer.cc \
 *     -o /tmp/rawdraw_2bpp_rendering_test && /tmp/rawdraw_2bpp_rendering_test
 */

#include "rawdraw/rawdraw.h"
#include "rawdraw/theme.h"
#include "rawdraw/style.h"
#include "ui/renderers/rawdraw/ap_transfer_renderer.h"

#include <cassert>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

// Minimal bitmap font stubs for ApTransferRenderer host rendering.
namespace {

bool StubGetGlyphDsc(const lv_font_t* font, lv_font_glyph_dsc_t* dsc_out,
                     uint32_t unicode_letter, uint32_t unicode_letter_next) {
    (void)font;
    (void)unicode_letter_next;
    if (unicode_letter == 0) return false;
    dsc_out->adv_w = 8;
    dsc_out->box_w = 6;
    dsc_out->box_h = 10;
    dsc_out->ofs_x = 1;
    dsc_out->ofs_y = 0;
    dsc_out->stride = 1;
    dsc_out->format = LV_FONT_GLYPH_FORMAT_A1;
    dsc_out->is_placeholder = 0;
    return true;
}

const void* StubGetGlyphBitmap(lv_font_glyph_dsc_t* g_dsc, struct _lv_draw_buf_t* draw_buf) {
    (void)g_dsc;
    (void)draw_buf;
    static const uint8_t kGlyph[10] = {
        0xFC, 0x84, 0x84, 0x84, 0x84, 0x84, 0x84, 0x84, 0x84, 0xFC
    };
    return kGlyph;
}

}  // namespace

const lv_font_t SourceHanSansSC_Regular_slim = {
    StubGetGlyphDsc,
    StubGetGlyphBitmap,
    16,
    3,
    0,
    0,
    0,
    0,
    0,
    nullptr,
    nullptr,
    nullptr,
};

const lv_font_t SourceHanSansSC_Medium_slim = {
    StubGetGlyphDsc,
    StubGetGlyphBitmap,
    18,
    4,
    0,
    0,
    0,
    0,
    0,
    nullptr,
    nullptr,
    nullptr,
};

namespace {

constexpr int kWidth = 400;
constexpr int kHeight = 300;
constexpr size_t kRowBytes2bpp = static_cast<size_t>((kWidth * 2 + 7) >> 3);
constexpr size_t kFrameBytes2bpp = kRowBytes2bpp * kHeight;

// Mirrors RawDrawUiManager::SnapshotQuickSwitchBacking / RestoreQuickSwitchBacking.
struct QuickSwitchBacking {
    int width = kWidth;
    int height = kHeight;
    std::vector<uint8_t> backing;

    void Snapshot(const uint8_t* fb) {
        if (!fb || width <= 0 || height <= 0) return;
        const size_t bytes_per_row = static_cast<size_t>((width * 2 + 7) >> 3);
        const size_t frame_bytes = bytes_per_row * static_cast<size_t>(height);
        backing.assign(fb, fb + frame_bytes);
    }

    void Restore(uint8_t* fb) {
        if (!fb || backing.empty()) return;
        const size_t bytes_per_row = static_cast<size_t>((width * 2 + 7) >> 3);
        const size_t frame_bytes = bytes_per_row * static_cast<size_t>(height);
        if (backing.size() != frame_bytes) return;
        std::memcpy(fb, backing.data(), frame_bytes);
        backing.clear();
    }
};

void TestQuickSwitch2bppSnapshotRestore() {
    rawdraw::SetFramebufferHeightHint(kHeight);
    std::vector<uint8_t> fb(kFrameBytes2bpp, 0x55);

    // Paint distinct 2bpp pattern across y=0..299, including QuickSwitch lower half y=150..258.
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            rawdraw::Color c = static_cast<rawdraw::Color>((x + y * 3) & 0x03);
            rawdraw::set_pixel(fb.data(), kWidth, x, y, c);
        }
    }
    const std::vector<uint8_t> original = fb;

    QuickSwitchBacking qs;
    qs.Snapshot(fb.data());
    assert(qs.backing.size() == 30000);

    // Paint QuickSwitch overlay across GetQuickSwitchBounds() = {(400-224)/2, 28+26, 224, 204} -> y=54..258.
    const rawdraw::Rect overlay = {(kWidth - 224) / 2, 28 + 26, 224, 204};
    rawdraw::DrawRect(fb.data(), kWidth, overlay, rawdraw::RED);
    // Also mutate bottom row y=299 to verify full framebuffer restore.
    rawdraw::set_pixel(fb.data(), kWidth, kWidth - 1, kHeight - 1, rawdraw::YELLOW);
    assert(fb != original);

    qs.Restore(fb.data());
    assert(qs.backing.empty());
    assert(fb == original);

    // Spot-check lower half of QuickSwitch bounds (y=150..258) and bottom edge (y=299).
    for (int y : {54, 149, 150, 200, 257, 299}) {
        for (int x : {0, 88, 200, 311, 399}) {
            rawdraw::Color expected = static_cast<rawdraw::Color>((x + y * 3) & 0x03);
            assert(rawdraw::get_pixel(fb.data(), kWidth, x, y) == expected);
        }
    }
    std::cout << "[PASS] QuickSwitch 2bpp snapshot & restore across y=0..299\n";
}

void TestDrawStyledRoundRectDitherClipping() {
    rawdraw::SetFramebufferHeightHint(kHeight);
    std::vector<uint8_t> fb(kFrameBytes2bpp, 0x55);  // All WHITE

    const rawdraw::Rect r = {40, 30, 120, 60};
    const int radius = 12;
    const rawdraw::PaintStyle style = rawdraw::MakePaint(
        rawdraw::BLACK, rawdraw::WHITE, rawdraw::RED, rawdraw::DitherToken::DitherGray, 2);

    rawdraw::DrawStyledRoundRect(fb.data(), kWidth, kHeight, r, radius, style);

    // Pixels outside the rounded corners must remain untouched (WHITE).
    int outside_corner_pixels = 0;
    int inside_dither_black_pixels = 0;
    for (int y = r.y; y < r.y + r.h; ++y) {
        for (int x = r.x; x < r.x + r.w; ++x) {
            const rawdraw::Color px = rawdraw::get_pixel(fb.data(), kWidth, x, y);
            if (!rawdraw::point_in_rounded_rect(x, y, r, radius)) {
                assert(px == rawdraw::WHITE);
                outside_corner_pixels++;
            } else if (px == rawdraw::BLACK) {
                inside_dither_black_pixels++;
            }
        }
    }
    assert(outside_corner_pixels > 0);
    assert(inside_dither_black_pixels > 0);

    // Check top-edge border pixel is expected border color (border drawn on top of dither fill).
    const rawdraw::Color expected_border =
#if CONFIG_ZECTRIX_EPD_PANEL_1BPP
        rawdraw::BLACK;
#else
        rawdraw::RED;
#endif
    assert(rawdraw::get_pixel(fb.data(), kWidth, r.x + r.w / 2, r.y) == expected_border);
    assert(rawdraw::get_pixel(fb.data(), kWidth, r.x + r.w / 2, r.y + 1) == expected_border);
    // Corner pixel (r.x, r.y) must be untouched WHITE.
    assert(rawdraw::get_pixel(fb.data(), kWidth, r.x, r.y) == rawdraw::WHITE);

    // Edge case 1: radius larger than half of min(w, h) must clamp cleanly without OOB.
    std::fill(fb.begin(), fb.end(), 0x55);
    const rawdraw::Rect small_r = {10, 10, 20, 16};
    rawdraw::DrawStyledRoundRect(fb.data(), kWidth, kHeight, small_r, 999, style);
    assert(rawdraw::get_pixel(fb.data(), kWidth, small_r.x, small_r.y) == rawdraw::WHITE);
    assert(rawdraw::get_pixel(fb.data(), kWidth, small_r.x + 10, small_r.y) == expected_border);

    // Edge case 2: rect partially outside framebuffer bounds must clamp cleanly.
    std::fill(fb.begin(), fb.end(), 0x55);
    const rawdraw::Rect edge_r = {-10, -5, 40, 30};
    rawdraw::DrawStyledRoundRect(fb.data(), kWidth, kHeight, edge_r, 8, style);
    // Bottom-right corner of edge_r is (29, 24); since radius=8, (29, 24) is outside rounded corner.
    assert(rawdraw::get_pixel(fb.data(), kWidth, 29, 24) == rawdraw::WHITE);

    std::cout << "[PASS] DrawStyledRoundRect dither clipping & edge clamping\n";
}

void TestApTransferRendererBoundsAndTitle() {
    rawdraw::SetFramebufferHeightHint(kHeight);
    std::vector<uint8_t> fb(kFrameBytes2bpp, 0x55);

    rawdraw::ApTransferRenderer renderer;
    renderer.Init(kWidth, kHeight);
    assert(renderer.GetTitle() == "WiFi 传图");

    renderer.SetInstructionContent("WiFi 配网", "ZecTrix", "", "http://192.168.4.1",
                                   "连接热点后打开页面配置 WiFi", "长按 BOOT 退出");
    assert(renderer.GetTitle() == "WiFi 配网");

    renderer.Render(fb.data(), kWidth, kHeight);

    // Status bar region (y=0..28) must remain completely clear (WHITE) since RawDrawUiManager owns it.
    for (int y = 0; y <= 28; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            assert(rawdraw::get_pixel(fb.data(), kWidth, x, y) == rawdraw::WHITE);
        }
    }

    // Also rows y=29..34 above the 60x60 Wi-Fi icon box (x=20..79, y=35..94) must have no protruding bar pixels.
    for (int y = 29; y < 35; ++y) {
        for (int x = 20; x < 80; ++x) {
            assert(rawdraw::get_pixel(fb.data(), kWidth, x, y) == rawdraw::WHITE);
        }
    }

    // Verify all 4 signal bars are drawn inside the 60x60 box interior (x in [22..77], y in [37..92]).
    const rawdraw::Color accent = rawdraw::ThemeManager::Get().ColorFor(rawdraw::ThemeToken::Accent);
    const int box_x = 20;
    const int box_y = 35;
    // Top border of 60x60 box at y=35 should be accent.
    assert(rawdraw::get_pixel(fb.data(), kWidth, box_x + 30, box_y) == accent);
    // Bottom border of 60x60 box at y=94 should be accent.
    assert(rawdraw::get_pixel(fb.data(), kWidth, box_x + 30, box_y + 59) == accent);

    // 4th bar: x = 20 + 10 + 3*(8+4) = 66..73, height=32, bar_y = 35 + 48 = 83 -> y = 51..82.
    assert(rawdraw::get_pixel(fb.data(), kWidth, 66, 50) == rawdraw::WHITE);  // 1px above 4th bar
    assert(rawdraw::get_pixel(fb.data(), kWidth, 66, 51) == accent);          // top of 4th bar
    assert(rawdraw::get_pixel(fb.data(), kWidth, 66, 82) == accent);          // bottom of 4th bar
    assert(rawdraw::get_pixel(fb.data(), kWidth, 66, 83) == rawdraw::WHITE);  // 1px below 4th bar

    // Restore default instructions and check title resets to AP transfer title.
    renderer.UseDefaultTransferInstructions();
    assert(renderer.GetTitle() == "WiFi 传图");

    std::cout << "[PASS] ApTransferRenderer title ownership & signal bar bounds\n";
}

void TestEpdDrawColorPixel2bppPacking() {
    constexpr uint8_t kDriverColorWhite = 0xff;
    constexpr uint8_t kDriverColorBlack = 0x00;

    auto epd_draw_color_pixel = [](uint8_t* buffer, int width, int height,
                                   uint16_t x, uint16_t y, uint8_t color) {
        if (!buffer || x >= static_cast<uint16_t>(width) || y >= static_cast<uint16_t>(height)) return;
        rawdraw::SetFramebufferHeightHint(height);
        rawdraw::set_pixel(buffer, width, x, y,
                           color == kDriverColorWhite ? rawdraw::WHITE : rawdraw::BLACK);
    };

    // Null buffer must safely no-op.
    epd_draw_color_pixel(nullptr, kWidth, kHeight, 0, 0, kDriverColorBlack);

    std::vector<uint8_t> fb(kFrameBytes2bpp, 0x55);  // All WHITE (01 01 01 01)

    // Draw BLACK at pixel (0, 0), (3, 0), (1, 150), (399, 299).
    epd_draw_color_pixel(fb.data(), kWidth, kHeight, 0, 0, kDriverColorBlack);
    epd_draw_color_pixel(fb.data(), kWidth, kHeight, 3, 0, kDriverColorBlack);
    epd_draw_color_pixel(fb.data(), kWidth, kHeight, 1, 150, kDriverColorBlack);
    epd_draw_color_pixel(fb.data(), kWidth, kHeight, 399, 299, kDriverColorBlack);
    // Out of bounds must no-op.
    epd_draw_color_pixel(fb.data(), kWidth, kHeight, 400, 0, kDriverColorBlack);
    epd_draw_color_pixel(fb.data(), kWidth, kHeight, 0, 300, kDriverColorBlack);

    // Byte 0 of row 0: px0=BLACK(00), px1=WHITE(01), px2=WHITE(01), px3=BLACK(00) => 0b00010100 = 0x14.
    assert(fb[0] == 0x14);
    assert(rawdraw::get_pixel(fb.data(), kWidth, 0, 0) == rawdraw::BLACK);
    assert(rawdraw::get_pixel(fb.data(), kWidth, 1, 0) == rawdraw::WHITE);
    assert(rawdraw::get_pixel(fb.data(), kWidth, 2, 0) == rawdraw::WHITE);
    assert(rawdraw::get_pixel(fb.data(), kWidth, 3, 0) == rawdraw::BLACK);
    assert(rawdraw::get_pixel(fb.data(), kWidth, 1, 150) == rawdraw::BLACK);
    assert(rawdraw::get_pixel(fb.data(), kWidth, 399, 299) == rawdraw::BLACK);

    // Overwrite (0, 0) back to WHITE => 0b01010100 = 0x54.
    epd_draw_color_pixel(fb.data(), kWidth, kHeight, 0, 0, kDriverColorWhite);
    assert(fb[0] == 0x54);
    assert(rawdraw::get_pixel(fb.data(), kWidth, 0, 0) == rawdraw::WHITE);

    std::cout << "[PASS] EPD_DrawColorPixel 2bpp packing & null/bounds safety\n";
}

// Mirrors the tiny-diff skip and busy/idle transition logic in CustomLcdDisplay::refresh_task_loop.
struct TinyDiffRefreshHarness {
    static constexpr int kTinyMaxStreak = 3;
    static constexpr uint32_t kTinyMaxAccumBits = 200;
    static constexpr float kMinDiffBitRatio = 0.005f;

    bool urgent_refresh = false;
    bool refresh_in_progress = false;
    bool display_busy = false;
    bool pending = false;
    int idle_callbacks = 0;
    int tiny_diff_streak = 0;
    uint32_t tiny_diff_accum_bits = 0;
    int stat_skip_tiny = 0;
    int stat_tiny_forced = 0;
    int refreshes_performed = 0;
    std::vector<uint8_t> prev_buffer;

    std::function<void()> on_refresh_idle;

    void UpdateDisplayBusyLocked() {
        display_busy = refresh_in_progress || pending || urgent_refresh;
    }

    bool CheckRefreshIdleLocked() {
        return !refresh_in_progress && !pending && !urgent_refresh;
    }

    void RunIteration(const std::vector<uint8_t>& tx_buf, uint32_t diff_bits, float diff_ratio,
                      bool urgent = false, bool force_full = false) {
        refresh_in_progress = true;
        UpdateDisplayBusyLocked();

        if (!urgent && !force_full && diff_ratio < kMinDiffBitRatio) {
            tiny_diff_streak++;
            tiny_diff_accum_bits += diff_bits;
            const bool force_due = (tiny_diff_streak >= kTinyMaxStreak) ||
                                   (tiny_diff_accum_bits >= kTinyMaxAccumBits);
            if (!force_due) {
                stat_skip_tiny++;
                urgent_refresh = false;
                refresh_in_progress = false;
                UpdateDisplayBusyLocked();
                const bool fire_idle_cb = CheckRefreshIdleLocked();
                if (fire_idle_cb && on_refresh_idle) {
                    on_refresh_idle();
                }
                return;  // prev_buffer intentionally unchanged!
            }
            stat_tiny_forced++;
        } else {
            tiny_diff_streak = 0;
            tiny_diff_accum_bits = 0;
        }

        refreshes_performed++;
        prev_buffer = tx_buf;
        refresh_in_progress = false;
        UpdateDisplayBusyLocked();
        const bool fire_idle_cb = CheckRefreshIdleLocked();
        if (fire_idle_cb && on_refresh_idle) {
            on_refresh_idle();
        }
        tiny_diff_streak = 0;
        tiny_diff_accum_bits = 0;
    }
};

void TestTinyDiffSkipResetsBusyAndPreservesPrevBuffer() {
    TinyDiffRefreshHarness h;
    h.prev_buffer = {0x55, 0x55, 0x55, 0x55};
    h.on_refresh_idle = [&]() { h.idle_callbacks++; };

    const std::vector<uint8_t> frame_with_tiny_diff = {0x54, 0x55, 0x55, 0x55};

    // 1st tiny diff: skipped, busy cleared, idle callback fired, prev_buffer preserved.
    h.RunIteration(frame_with_tiny_diff, 1, 0.0001f);
    assert(h.stat_skip_tiny == 1);
    assert(h.refreshes_performed == 0);
    assert(!h.refresh_in_progress);
    assert(!h.urgent_refresh);
    assert(!h.display_busy);
    assert(h.idle_callbacks == 1);
    assert(h.prev_buffer[0] == 0x55);

    // 2nd tiny diff: still skipped, still resets busy & fires idle callback.
    h.RunIteration(frame_with_tiny_diff, 1, 0.0001f);
    assert(h.stat_skip_tiny == 2);
    assert(h.refreshes_performed == 0);
    assert(!h.refresh_in_progress);
    assert(!h.display_busy);
    assert(h.idle_callbacks == 2);
    assert(h.prev_buffer[0] == 0x55);

    // 3rd tiny diff hits kTinyMaxStreak -> forced refresh updates prev_buffer.
    h.RunIteration(frame_with_tiny_diff, 1, 0.0001f);
    assert(h.stat_tiny_forced == 1);
    assert(h.refreshes_performed == 1);
    assert(!h.refresh_in_progress);
    assert(!h.display_busy);
    assert(h.idle_callbacks == 3);
    assert(h.prev_buffer == frame_with_tiny_diff);

    std::cout << "[PASS] Tiny-diff skip clears busy/idle state and preserves prev_buffer\n";
}

}  // namespace

int main() {
    TestQuickSwitch2bppSnapshotRestore();
    TestDrawStyledRoundRectDitherClipping();
    TestApTransferRendererBoundsAndTitle();
    TestEpdDrawColorPixel2bppPacking();
    TestTinyDiffSkipResetsBusyAndPreservesPrevBuffer();
    std::cout << "All 2bpp rendering, setup header, and refresh state tests passed!\n";
    return 0;
}
