/**
 * @file home_renderer.h
 * @brief Home launcher page renderer for rawdraw mode
 *
 * Grid of application entries (schedule, gallery, AP transfer,
 * WiFi config, settings). UP/DOWN moves the selection, BOOT enters
 * the selected app (dispatched by RawDrawUiManager).
 */

#ifndef RAWDRAW_HOME_RENDERER_H
#define RAWDRAW_HOME_RENDERER_H

#include "page_renderer.h"

namespace rawdraw {

/**
 * @brief Action bound to a home launcher entry
 */
enum class HomeAction : uint8_t {
    OpenSchedule,    // 儿童日程 (今日计划)
    OpenGallery,     // 相册
    OpenWeather,     // 天气
    OpenCalendar,    // 日历
    StartApTransfer, // 热点传图
    OpenSettings,    // 设置
};

/**
 * @brief Home launcher page renderer
 */
class HomeRenderer : public PageRenderer {
public:
    HomeRenderer();
    ~HomeRenderer() override;

    void Init(int width, int height) override;
    void Render(uint8_t* fb, int width, int height) override;
    bool HandleInput(const ButtonEvent& event) override;

    /**
     * @brief Action of the currently selected entry
     */
    HomeAction GetSelectedAction() const;

private:
    struct HomeItem {
        HomeAction action;
        const char* label;
        const char* icon;  // UTF-8 FontAwesome codepoint
        const char* hint;  // Short description shown under the label
        const lv_font_t* icon_font = nullptr;  // nullptr = fa_settings_16
    };

    static const HomeItem* Items(int* count);

    const lv_font_t* label_font_;
    const lv_font_t* hint_font_;
    const lv_font_t* icon_font_;
    int selected_ = 0;
};

}  // namespace rawdraw

#endif  // RAWDRAW_HOME_RENDERER_H
