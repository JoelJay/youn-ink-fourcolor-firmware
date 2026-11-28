#include "schedule_summary_renderer.h"

#include "rawdraw/components/footer_bar.h"
#include "rawdraw/layout_utils.h"
#include "rawdraw/rawdraw.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <esp_heap_caps.h>

namespace rawdraw {
namespace {

constexpr int kCardY = 103;
constexpr int kCardW = 116;
constexpr int kCardH = 105;
constexpr int kCardGap = 10;

void DrawCenteredText(uint8_t* fb, int w, int h, int x, int y, int box_w, int box_h,
                      const char* text, const lv_font_t* font, Color color) {
    const int text_w = MeasureTextWidth(text, font);
    DrawText(fb, w, x + std::max(0, (box_w - text_w) / 2),
             InkCenteredTextTopYInBox(font, text, y, box_h, 0), text, font, color, h);
}

int DoneCount(const schedule_manifest_t& manifest) {
    int done = 0;
    for (int i = 0; i < manifest.task_count; ++i) {
        if (strcmp(manifest.tasks[i].status, "done") == 0) ++done;
    }
    return done;
}

}  // namespace

ScheduleSummaryRenderer::ScheduleSummaryRenderer() {
    illus_small_buf_ = static_cast<uint8_t*>(
        heap_caps_calloc(SCHEDULE_MAX_TASKS, SCHEDULE_ILLUS_SMALL_SIZE, MALLOC_CAP_SPIRAM));
}

ScheduleSummaryRenderer::~ScheduleSummaryRenderer() {
    if (illus_small_buf_) heap_caps_free(illus_small_buf_);
}

void ScheduleSummaryRenderer::Init(int width, int height) {
    width_ = width;
    height_ = height;
    memset(illus_loaded_, 0, sizeof(illus_loaded_));
    needs_full_refresh_ = true;
}

void ScheduleSummaryRenderer::SetManifest(const schedule_manifest_t& manifest) {
    manifest_ = manifest;
    memset(illus_loaded_, 0, sizeof(illus_loaded_));
    needs_full_refresh_ = true;
}

void ScheduleSummaryRenderer::Render(uint8_t* fb, int width, int height) {
    if (!fb) return;
    DrawRect(fb, width, {0, Style::kStatusBarHeight, width,
                         height - Style::kStatusBarHeight}, WHITE);
    DrawHeader(fb, width, height);
    DrawStats(fb, width, height);
    DrawStars(fb, width, height);
    DrawTaskGrid(fb, width, height);
    DrawNextTask(fb, width, height);
    DrawFooter(fb, width, height);
    needs_full_refresh_ = false;
}

void ScheduleSummaryRenderer::DrawHeader(uint8_t* fb, int w, int h) {
    DrawCenteredText(fb, w, h, 10, 33, w - 20, 28,
                     "今天真棒", &SourceHanSansSC_Medium_slim, BLACK);
}

void ScheduleSummaryRenderer::DrawStats(uint8_t* fb, int w, int h) {
    char stats[32];
    snprintf(stats, sizeof(stats), "完成 %d/%d", DoneCount(manifest_), manifest_.task_count);
    DrawCenteredText(fb, w, h, 10, 59, w - 20, 25,
                     stats, &SourceHanSansSC_Medium_slim, BLACK);
}

void ScheduleSummaryRenderer::DrawStars(uint8_t* fb, int w, int h) {
    const int total = std::min(manifest_.task_count, 10);
    const int done = DoneCount(manifest_);
    if (total <= 0) return;
    constexpr int spacing = 30;
    const int start_x = (w - (total - 1) * spacing) / 2;
    for (int i = 0; i < total; ++i) {
        const Point center = {start_x + i * spacing, 92};
        if (i < done) DrawCircle(fb, w, center, 8, YELLOW);
        else DrawCircleBorder(fb, w, center, 8, 1, BLACK);
        if (i < done) DrawCircle(fb, w, center, 2, RED);
    }
}

void ScheduleSummaryRenderer::DrawTaskGrid(uint8_t* fb, int w, int h) {
    int card = 0;
    for (int i = 0; i < manifest_.task_count && card < 3; ++i) {
        if (strcmp(manifest_.tasks[i].status, "done") != 0) continue;
        const int x = 10 + card * (kCardW + kCardGap);
        DrawRoundRect(fb, w, h, {x, kCardY, kCardW, kCardH}, 8, WHITE, BLACK, 1);

        if (!illus_loaded_[i] && manifest_.tasks[i].illus_id[0] &&
            manifest_.tasks[i].illus_sha[0] && illus_small_buf_) {
            illus_loaded_[i] = schedule_sync_fetch_illustration(
                manifest_.tasks[i].illus_id, SCHEDULE_ILLUS_SMALL_W,
                SCHEDULE_ILLUS_SMALL_H, IllusSmall(i), SCHEDULE_ILLUS_SMALL_SIZE) == 0;
        }
        if (illus_loaded_[i]) {
            DrawBitmap2bpp(fb, w, h, x + 18, kCardY + 2, IllusSmall(i),
                           SCHEDULE_ILLUS_SMALL_W, SCHEDULE_ILLUS_SMALL_H);
        }
        DrawRoundRect(fb, w, h, {x + 2, kCardY + 80, kCardW - 4, 23},
                      4, YELLOW, BLACK, 1);
        DrawCenteredText(fb, w, h, x + 4, kCardY + 80, kCardW - 8, 23,
                         manifest_.tasks[i].name, &SourceHanSansSC_Regular_slim, BLACK);
        ++card;
    }
}

void ScheduleSummaryRenderer::DrawNextTask(uint8_t* fb, int w, int h) {
    DrawRoundRect(fb, w, h, {50, 222, 300, 45}, 10, YELLOW, RED, 2);
    DrawCenteredText(fb, w, h, 50, 222, 300, 45,
                     "太棒了", &SourceHanSansSC_Schedule_36, RED);
}

void ScheduleSummaryRenderer::DrawFooter(uint8_t* fb, int w, int h) {
    FooterBar footer;
    footer.SetBounds(w, h);
    footer.SetText(nullptr, nullptr, "确认 返回");
    footer.Draw(fb, w, h);
}

bool ScheduleSummaryRenderer::HandleInput(const ButtonEvent& event) {
    if (event.type == ButtonEvent::kBootClick) {
        needs_full_refresh_ = true;
        return true;
    }
    return false;
}

}  // namespace rawdraw
