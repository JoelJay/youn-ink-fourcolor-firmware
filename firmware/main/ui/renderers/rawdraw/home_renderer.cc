/**
 * @file home_renderer.cc
 * @brief Home launcher page renderer implementation
 */

#include "home_renderer.h"
#include "rawdraw/rawdraw.h"
#include "rawdraw/theme.h"
#include "rawdraw/style.h"
#include "rawdraw/layout_utils.h"

// External font references (fa_settings.h pulls in lvgl.h which conflicts
// with font_engine.h in renderer TUs, so declare the font directly).
extern const lv_font_t SourceHanSansSC_Regular_slim;
extern const lv_font_t SourceHanSansSC_Medium_slim;
extern const lv_font_t fa_settings_16;
extern const lv_font_t weather_icons_16;

// FontAwesome v4 codepoints from fa_settings_16 (see fa_settings.h) and weather_icons_16
#define HOME_ICON_CALENDAR "\xef\x81\xb3"  // U+F073 日程/日历
#define HOME_ICON_IMAGE    "\xef\x80\xbe"  // U+F03E 相册
#define HOME_ICON_SUN      "\xef\x86\x85"  // U+F185 天气
#define HOME_ICON_LINK     "\xef\x8c\x81"  // U+F0C1 传图
#define HOME_ICON_GEAR     "\xef\x80\x93"  // U+F013 设置

namespace rawdraw {

namespace {

// Grid layout: 3 columns x 2 rows inside the content area.
constexpr int kGridCols = 3;
constexpr int kGridMarginX = 14;
constexpr int kGridGap = 10;
constexpr int kGridTop = Style::kStatusBarHeight + 10;
constexpr int kFooterH = Style::kFooterBarHeight;

}  // namespace

const HomeRenderer::HomeItem* HomeRenderer::Items(int* count) {
    static const HomeItem kItems[] = {
        {HomeAction::OpenSchedule,    "儿童日程", HOME_ICON_CALENDAR, "今日计划", nullptr},
        {HomeAction::OpenGallery,     "相册",     HOME_ICON_IMAGE,    "照片浏览", nullptr},
        {HomeAction::OpenWeather,     "天气",     HOME_ICON_SUN,      "实时预报", &weather_icons_16},
        {HomeAction::OpenCalendar,    "日历",     HOME_ICON_CALENDAR, "黄历月历", nullptr},
        {HomeAction::StartApTransfer, "热点传图", HOME_ICON_LINK,     "手机传照片", nullptr},
        {HomeAction::OpenSettings,    "设置",     HOME_ICON_GEAR,     "系统选项", nullptr},
    };
    if (count) *count = static_cast<int>(sizeof(kItems) / sizeof(kItems[0]));
    return kItems;
}

HomeRenderer::HomeRenderer()
    : label_font_(&SourceHanSansSC_Medium_slim)
    , hint_font_(&SourceHanSansSC_Regular_slim)
    , icon_font_(&fa_settings_16) {
}

HomeRenderer::~HomeRenderer() = default;

void HomeRenderer::Init(int width, int height) {
    width_ = width;
    height_ = height;
}

HomeAction HomeRenderer::GetSelectedAction() const {
    int count = 0;
    const HomeItem* items = Items(&count);
    const int idx = (selected_ >= 0 && selected_ < count) ? selected_ : 0;
    return items[idx].action;
}

bool HomeRenderer::HandleInput(const ButtonEvent& event) {
    int count = 0;
    Items(&count);
    switch (event.type) {
        case ButtonEvent::kUpClick:
            selected_ = (selected_ + count - 1) % count;
            return true;
        case ButtonEvent::kDownClick:
            selected_ = (selected_ + 1) % count;
            return true;
        default:
            return false;
    }
}

void HomeRenderer::Render(uint8_t* fb, int width, int height) {
    int count = 0;
    const HomeItem* items = Items(&count);
    const auto& theme = ThemeManager::Get();
    const PaintStyle card_style = theme.Component(ComponentRole::CardDefault);
    const PaintStyle selected_style = theme.Component(ComponentRole::ButtonSelected);
    const PaintStyle text_style = theme.Style(ThemeToken::TextPrimary);
    const PaintStyle secondary_style = theme.Style(ThemeToken::TextSecondary);
    const PaintStyle border_style = theme.Style(ThemeToken::Border);
    const PaintStyle shadow_style = theme.Style(ThemeToken::Shadow);

    const int rows = (count + kGridCols - 1) / kGridCols;
    const int tile_w = (width - 2 * kGridMarginX - (kGridCols - 1) * kGridGap) / kGridCols;
    const int footer_top = height - kFooterH;
    const int grid_h = footer_top - kGridTop - 6;
    const int tile_h = (grid_h - (rows - 1) * kGridGap) / rows;

    for (int i = 0; i < count; ++i) {
        const int col = i % kGridCols;
        const int row = i / kGridCols;
        const int x = kGridMarginX + col * (tile_w + kGridGap);
        const int y = kGridTop + row * (tile_h + kGridGap);
        const bool selected = (i == selected_);
        const PaintStyle& style = selected ? selected_style : card_style;

        if (selected) {
            // Macintosh-style offset shadow behind the selected tile.
            DrawStyledRoundRect(fb, width, height,
                                {x + 2, y + 2, tile_w, tile_h},
                                Style::kBorderRadiusMD, shadow_style);
        }
        DrawStyledRoundRect(fb, width, height, {x, y, tile_w, tile_h},
                            Style::kBorderRadiusMD, style);
        if (selected) {
            DrawRoundRectBorder(fb, width, height, {x, y, tile_w, tile_h},
                                Style::kBorderRadiusMD, 2, style.border);
        }

        const Color content_color = style.fg;

        // Icon centered near the top of the tile
        if (items[i].icon && items[i].icon[0] != '\0') {
            const lv_font_t* tile_icon_font = items[i].icon_font ? items[i].icon_font : icon_font_;
            const int icon_w = MeasureTextWidth(items[i].icon, tile_icon_font);
            const int icon_y = InkCenteredTextTopY(tile_icon_font, items[i].icon,
                                                   y + tile_h / 4 + 4, 0);
            DrawText(fb, width, x + (tile_w - icon_w) / 2, icon_y,
                     items[i].icon, tile_icon_font, content_color, height);
        }

        // Label centered vertically
        const int label_w = MeasureTextWidth(items[i].label, label_font_);
        const int label_y = InkCenteredTextTopY(label_font_, items[i].label,
                                                y + tile_h / 2 + 6, 0);
        DrawText(fb, width, x + (tile_w - label_w) / 2, label_y,
                 items[i].label, label_font_, content_color, height);

        // Hint near the bottom
        if (items[i].hint && items[i].hint[0] != '\0') {
            const int hint_w = MeasureTextWidth(items[i].hint, hint_font_);
            const int hint_y = InkCenteredTextTopY(hint_font_, items[i].hint,
                                                   y + tile_h * 3 / 4 + 6, 0);
            const Color hint_color = selected ? content_color : secondary_style.fg;
            DrawText(fb, width, x + (tile_w - hint_w) / 2, hint_y,
                     items[i].hint, hint_font_, hint_color, height);
        }
    }

    // Footer hint bar
    DrawHLine(fb, width, footer_top, 2, width - 3, border_style.border);
    const char* hint = "上/下 选择   BOOT 进入   长按上键回首页";
    DrawStyledText(fb, width, kGridMarginX,
                   InkCenteredTextTopYInBox(hint_font_, hint, footer_top, kFooterH, 0),
                   hint, hint_font_, secondary_style, height);
}

}  // namespace rawdraw
