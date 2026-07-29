#include "schedule_detail_renderer.h"

#include "rawdraw/layout_utils.h"
#include "rawdraw/rawdraw.h"

#include <algorithm>
#include <esp_heap_caps.h>

namespace rawdraw {
namespace {

constexpr int kCardX = 54;
constexpr int kCardY = Style::kStatusBarHeight + 6;
constexpr int kCardW = 292;
constexpr int kCardH = 201;
constexpr int kIllusX = 115;
constexpr int kIllusY = 39;
constexpr int kButtonX = 62;
constexpr int kButtonY = 241;
constexpr int kButtonW = 276;
constexpr int kButtonH = 33;

void DrawCenteredText(uint8_t* fb, int w, int h, int x, int y, int box_w, int box_h,
                      const char* text, const lv_font_t* font, Color color) {
    const int text_w = MeasureTextWidth(text, font);
    DrawText(fb, w, x + std::max(0, (box_w - text_w) / 2),
             InkCenteredTextTopYInBox(font, text, y, box_h, 0), text, font, color, h);
}

}  // namespace

ScheduleDetailRenderer::ScheduleDetailRenderer() {
    illus_large_ = static_cast<uint8_t*>(
        heap_caps_calloc(1, SCHEDULE_ILLUS_LARGE_SIZE, MALLOC_CAP_SPIRAM));
}

ScheduleDetailRenderer::~ScheduleDetailRenderer() {
    if (illus_large_) heap_caps_free(illus_large_);
}

void ScheduleDetailRenderer::Init(int width, int height) {
    width_ = width;
    height_ = height;
    illus_loaded_ = false;
    button_pressed_ = false;
    needs_full_refresh_ = true;
}

void ScheduleDetailRenderer::SetTask(const schedule_task_t& task) {
    task_ = task;
    illus_loaded_ = false;
    button_pressed_ = false;
    needs_full_refresh_ = true;
}

void ScheduleDetailRenderer::Render(uint8_t* fb, int width, int height) {
    if (!fb) return;
    DrawRect(fb, width, {0, Style::kStatusBarHeight, width,
                         height - Style::kStatusBarHeight}, WHITE);
    DrawHeader(fb, width, height);
    DrawIllustration(fb, width, height);
    DrawTaskInfo(fb, width, height);
    DrawCompleteButton(fb, width, height);
    needs_full_refresh_ = false;
}

void ScheduleDetailRenderer::DrawHeader(uint8_t* fb, int w, int h) {
    DrawRoundRect(fb, w, h, {kCardX, kCardY, kCardW, kCardH}, 10, WHITE, YELLOW, 3);
}

void ScheduleDetailRenderer::DrawIllustration(uint8_t* fb, int w, int h) {
    if (!illus_loaded_ && task_.illus_lg_id[0] && task_.illus_lg_sha[0] && illus_large_) {
        illus_loaded_ = schedule_sync_fetch_illustration(
            task_.illus_lg_id, SCHEDULE_ILLUS_LARGE_W, SCHEDULE_ILLUS_LARGE_H,
            illus_large_, SCHEDULE_ILLUS_LARGE_SIZE) == 0;
    }
    if (illus_loaded_) {
        DrawBitmap2bpp(fb, w, h, kIllusX, kIllusY, illus_large_,
                       SCHEDULE_ILLUS_LARGE_W, SCHEDULE_ILLUS_LARGE_H);
    } else {
        DrawCenteredText(fb, w, h, kIllusX, kIllusY,
                         SCHEDULE_ILLUS_LARGE_W, SCHEDULE_ILLUS_LARGE_H,
                         task_.name, &SourceHanSansSC_Schedule_36, BLACK);
    }
}

void ScheduleDetailRenderer::DrawTaskInfo(uint8_t* fb, int w, int h) {
    DrawCenteredText(fb, w, h, kCardX + 8, 169, kCardW - 16, 42,
                     task_.name, &SourceHanSansSC_Schedule_36, BLACK);
    const char* secondary = task_.duration[0] ? task_.duration : task_.tags;
    if (secondary[0]) {
        DrawCenteredText(fb, w, h, kCardX + 8, 209, kCardW - 16, 20,
                         secondary, &SourceHanSansSC_Regular_slim,
                         task_.tags[0] && !task_.duration[0] ? RED : BLACK);
    }
}

void ScheduleDetailRenderer::DrawCompleteButton(uint8_t* fb, int w, int h) {
    const Color bg = button_pressed_ ? BLACK : RED;
    DrawRoundRect(fb, w, h, {kButtonX, kButtonY, kButtonW, kButtonH}, 10, bg, bg, 0);
    DrawCenteredText(fb, w, h, kButtonX, kButtonY, kButtonW, kButtonH,
                     "完成了", &SourceHanSansSC_Medium_slim, WHITE);
}

bool ScheduleDetailRenderer::HandleInput(const ButtonEvent& event) {
    if (event.type == ButtonEvent::kBootClick) {
        button_pressed_ = true;
        needs_full_refresh_ = true;
        if (done_cb_) done_cb_(task_.id);
        return true;
    }
    if (event.type == ButtonEvent::kBootLongPress) {
        needs_full_refresh_ = true;
        return true;
    }
    return false;
}

}  // namespace rawdraw
