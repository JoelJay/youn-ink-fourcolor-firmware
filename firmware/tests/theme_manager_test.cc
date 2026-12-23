/*
 * Host regression test (4-color):
 *   c++ -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined
 *     -I main -I main/rawdraw
 *     tests/theme_manager_test.cc main/rawdraw/theme.cc main/rawdraw/rawdraw.cc
 *     -o /tmp/theme_manager_test_4c && /tmp/theme_manager_test_4c
 *
 * Host regression test (1bpp):
 *   c++ -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined
 *     -DCONFIG_ZECTRIX_EPD_PANEL_1BPP=1
 *     -I main -I main/rawdraw
 *     tests/theme_manager_test.cc main/rawdraw/theme.cc main/rawdraw/rawdraw.cc
 *     -o /tmp/theme_manager_test_1bpp && /tmp/theme_manager_test_1bpp
 */

#include "rawdraw/theme.h"
#include "rawdraw/rawdraw.h"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <vector>

namespace {

using namespace rawdraw;

const ThemeId kAllThemes[] = {
    ThemeId::Industrial,
    ThemeId::BrightLemon,
    ThemeId::Console,
    ThemeId::PeachPaper,
    ThemeId::Sticker,
    ThemeId::CandyPop,
};

const Color kAllColors[] = {
    BLACK,
    WHITE,
    YELLOW,
    RED,
};

void TestAllThemesContrast() {
    const auto& theme = ThemeManager::Get();
    const int token_count = static_cast<int>(ThemeToken::Count);

    // Runtime theme remains locked to Industrial.
    assert(ThemeManager::ThemeCount() == 1);
    assert(theme.CurrentId() == ThemeId::Industrial);
    ThemeManager::Get().SetTheme(ThemeId::Console);
    assert(theme.CurrentId() == ThemeId::Industrial);

    // Active theme: ColorFor(token) never equals BackgroundPrimary.bg.
    const Color active_paper = theme.Style(ThemeToken::BackgroundPrimary).bg;
    for (int t = 0; t < token_count; ++t) {
        const auto token = static_cast<ThemeToken>(t);
        const Color ink = theme.ColorFor(token);
        assert(ink != active_paper);
        for (Color surface : kAllColors) {
            assert(theme.InkOn(token, surface) != surface);
        }
    }

    // All six themes in kThemes: ColorFor and InkOn always maintain contrast.
    for (ThemeId id : kAllThemes) {
        const Color paper = theme.Style(id, ThemeToken::BackgroundPrimary).bg;
        for (int t = 0; t < token_count; ++t) {
            const auto token = static_cast<ThemeToken>(t);
            const Color ink = theme.ColorFor(id, token);
            assert(ink != paper);
            for (Color surface : kAllColors) {
                assert(theme.InkOn(id, token, surface) != surface);
            }
        }
    }
}

void TestPanelSpecificSemantics() {
    const auto& theme = ThemeManager::Get();

#if CONFIG_ZECTRIX_EPD_PANEL_1BPP
    assert(theme.Style(ThemeToken::BackgroundPrimary).bg == WHITE);
    for (int t = 0; t < static_cast<int>(ThemeToken::Count); ++t) {
        const auto token = static_cast<ThemeToken>(t);
        assert(theme.ColorFor(token) == BLACK);
        assert(theme.InkOn(token, BLACK) == WHITE);
    }
#else
    // Industrial (Nintendo Pop) on 4-color panel:
    assert(theme.Style(ThemeToken::BackgroundPrimary).bg == WHITE);
    assert(theme.ColorFor(ThemeToken::Accent) == RED);
    assert(theme.ColorFor(ThemeToken::Danger) == RED);
    assert(theme.ColorFor(ThemeToken::Selected) == RED);
    assert(theme.ColorFor(ThemeToken::Focus) == RED);
    assert(theme.ColorFor(ThemeToken::Badge) == RED);
    assert(theme.ColorFor(ThemeToken::ProgressFill) == RED);
    assert(theme.ColorFor(ThemeToken::TextPrimary) == BLACK);
    assert(theme.ColorFor(ThemeToken::Border) == BLACK);

    // Filled controls preserve white fg on red bg.
    const PaintStyle accent = theme.Style(ThemeToken::Accent);
    assert(accent.fg == WHITE && accent.bg == RED);
    const PaintStyle btn_sel = theme.Component(ComponentRole::ButtonSelected);
    assert(btn_sel.fg == WHITE && btn_sel.bg == RED);
    const PaintStyle btn_danger = theme.Component(ComponentRole::ButtonDanger);
    assert(btn_danger.fg == WHITE && btn_danger.bg == RED);
    const PaintStyle badge = theme.Style(ThemeToken::Badge);
    assert(badge.fg == WHITE && badge.bg == RED);

    // Dark theme (Console) resolves Accent on BLACK surface to YELLOW.
    assert(theme.Style(ThemeId::Console, ThemeToken::BackgroundPrimary).bg == BLACK);
    assert(theme.ColorFor(ThemeId::Console, ThemeToken::Accent) == YELLOW);
    assert(theme.ColorFor(ThemeId::Console, ThemeToken::TextPrimary) == WHITE);
    assert(theme.ColorFor(ThemeId::Console, ThemeToken::Danger) == WHITE);
#endif
}

void TestStyledRectAndInkDrawing() {
    constexpr int kW = 120;
    constexpr int kH = 60;
    std::vector<uint8_t> fb((kW * 2 + 7) / 8 * kH, 0x55);  // WHITE
    SetFramebufferHeightHint(kH);

    const auto& theme = ThemeManager::Get();
    // Draw a filled danger button and verify bg/fg colors are preserved.
    const PaintStyle danger_btn = theme.Component(ComponentRole::ButtonDanger);
    DrawStyledRect(fb.data(), kW, {10, 10, 40, 20}, danger_btn);
    // Draw paper-surface accent ink next to it.
    DrawRect(fb.data(), kW, {60, 10, 40, 20}, theme.ColorFor(ThemeToken::Accent));

    const Color btn_px = get_pixel(fb.data(), kW, 25, 20);
    const Color accent_px = get_pixel(fb.data(), kW, 75, 20);
#if CONFIG_ZECTRIX_EPD_PANEL_1BPP
    // 1bpp degrades red filled buttons to dithered white card with black fg,
    // and paper accent ink to solid black.
    assert(danger_btn.fg == BLACK);
    assert(accent_px == BLACK);
    (void)btn_px;
#else
    assert(btn_px == RED);
    assert(danger_btn.fg == WHITE);
    assert(accent_px == RED);
#endif
}

}  // namespace

int main() {
    TestAllThemesContrast();
    TestPanelSpecificSemantics();
    TestStyledRectAndInkDrawing();
#if CONFIG_ZECTRIX_EPD_PANEL_1BPP
    std::cout << "theme_manager_test (1bpp): PASS\n";
#else
    std::cout << "theme_manager_test (4-color): PASS\n";
#endif
    return 0;
}
