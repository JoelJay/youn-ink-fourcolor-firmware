#include "schedule_overview_renderer.h"

#include "rawdraw/components/footer_bar.h"
#include "rawdraw/layout_utils.h"
#include "rawdraw/rawdraw.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <esp_heap_caps.h>
#include <esp_log.h>

namespace rawdraw {
namespace {

constexpr int kHeroX = 8;
constexpr int kHeroY = Style::kStatusBarHeight + 6;
constexpr int kHeroW = 384;
constexpr int kHeroH = 154;
constexpr int kHeroImageX = 18;
constexpr int kHeroImageY = kHeroY + 12;
constexpr int kHeroTextX = 204;
constexpr int kHeroTextW = 174;
constexpr int kUpcomingY = 190;
constexpr int kUpcomingW = 120;
constexpr int kUpcomingH = 84;
constexpr int kUpcomingGap = 10;
constexpr int kUpcomingLabelH = 20;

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

ScheduleOverviewRenderer::ScheduleOverviewRenderer() {
    illus_small_buf_ = static_cast<uint8_t*>(
        heap_caps_calloc(SCHEDULE_MAX_TASKS, SCHEDULE_ILLUS_SMALL_SIZE, MALLOC_CAP_SPIRAM));
    illus_large_buf_ = static_cast<uint8_t*>(
        heap_caps_calloc(SCHEDULE_MAX_TASKS, SCHEDULE_ILLUS_LARGE_SIZE, MALLOC_CAP_SPIRAM));
}

ScheduleOverviewRenderer::~ScheduleOverviewRenderer() {
    if (illus_small_buf_) heap_caps_free(illus_small_buf_);
    if (illus_large_buf_) heap_caps_free(illus_large_buf_);
}

void ScheduleOverviewRenderer::Init(int width, int height) {
    width_ = width;
    height_ = height;
    needs_full_refresh_ = true;
}

void ScheduleOverviewRenderer::SetManifest(const schedule_manifest_t& manifest) {
    int next_browsed_index = -1;
    const int old_current = manifest_.current_task_index;
    const int new_current = manifest.current_task_index;
    const bool same_active_task = old_current >= 0 && old_current < manifest_.task_count &&
                                  new_current >= 0 && new_current < manifest.task_count &&
                                  manifest_.tasks[old_current].id == manifest.tasks[new_current].id;
    if (browsed_task_index_ >= 0 && browsed_task_index_ < manifest_.task_count &&
        same_active_task && manifest_.read_only == manifest.read_only &&
        strcmp(manifest_.date, manifest.date) == 0) {
        const int browsed_id = manifest_.tasks[browsed_task_index_].id;
        for (int i = 0; i < manifest.task_count; ++i) {
            if (manifest.tasks[i].id == browsed_id) {
                next_browsed_index = i;
                break;
            }
        }
    }
    manifest_ = manifest;
    has_manifest_ = true;
    sync_failed_ = false;
    browsed_task_index_ = next_browsed_index;
    memset(illus_large_loaded_, 0, sizeof(illus_large_loaded_));
    memset(illus_loaded_, 0, sizeof(illus_loaded_));
    needs_full_refresh_ = true;
}

bool ScheduleOverviewRenderer::HasLargeIllustration(int index) const {
    return index >= 0 && index < manifest_.task_count &&
           illus_large_buf_ != nullptr && illus_large_loaded_[index];
}

bool ScheduleOverviewRenderer::HasSmallIllustration(int index) const {
    return index >= 0 && index < manifest_.task_count &&
           illus_small_buf_ != nullptr && illus_loaded_[index];
}

const uint8_t* ScheduleOverviewRenderer::GetLargeIllustrationData(int index) const {
    return HasLargeIllustration(index) ? IllusLarge(index) : nullptr;
}

const uint8_t* ScheduleOverviewRenderer::GetSmallIllustrationData(int index) const {
    return HasSmallIllustration(index) ? IllusSmall(index) : nullptr;
}

void ScheduleOverviewRenderer::SetLargeIllustration(int index, const char* illus_id,
                                                    const uint8_t* data, size_t size) {
    if (!illus_large_buf_ || !illus_id || !data || size != SCHEDULE_ILLUS_LARGE_SIZE) return;
    if (index < 0 || index >= manifest_.task_count) return;
    if (strcmp(manifest_.tasks[index].illus_lg_id, illus_id) != 0) return;
    memcpy(IllusLarge(index), data, size);
    illus_large_loaded_[index] = true;
}

void ScheduleOverviewRenderer::SetSmallIllustration(int index, const char* illus_id,
                                                    const uint8_t* data, size_t size) {
    if (!illus_small_buf_ || !illus_id || !data || size != SCHEDULE_ILLUS_SMALL_SIZE) return;
    if (index < 0 || index >= manifest_.task_count) return;
    if (strcmp(manifest_.tasks[index].illus_id, illus_id) != 0) return;
    memcpy(IllusSmall(index), data, size);
    illus_loaded_[index] = true;
}

void ScheduleOverviewRenderer::Render(uint8_t* fb, int width, int height) {
    if (!fb) return;
    DrawRect(fb, width, {0, Style::kStatusBarHeight, width,
                         height - Style::kStatusBarHeight}, WHITE);
    if (manifest_.task_count == 0) {
        const char* message = sync_failed_ ? "日程同步失败" :
                              has_manifest_ ? "今天暂无日程" : "加载中...";
        DrawCenteredText(fb, width, height, 10, Style::kStatusBarHeight,
                         width - 20, height - Style::kStatusBarHeight - 24,
                         message, &SourceHanSansSC_Regular_slim, BLACK);
        DrawFooter(fb, width, height);
        needs_full_refresh_ = false;
        return;
    }
    DrawMainCard(fb, width, height);
    DrawUpcomingSection(fb, width, height);
    DrawFooter(fb, width, height);
    needs_full_refresh_ = false;
}

void ScheduleOverviewRenderer::DrawMainCard(uint8_t* fb, int w, int h) {
    const int cur = GetVisibleTaskIndex();
    if (cur < 0 || cur >= manifest_.task_count) return;
    const schedule_task_t& task = manifest_.tasks[cur];

    DrawRoundRect(fb, w, h, {kHeroX, kHeroY, kHeroW, kHeroH}, 10, YELLOW, BLACK, 2);

    DrawRoundRect(fb, w, h,
                  {kHeroImageX - 2, kHeroImageY - 2,
                   SCHEDULE_ILLUS_LARGE_W + 4, SCHEDULE_ILLUS_LARGE_H + 4},
                  8, WHITE, BLACK, 1);
    if (illus_large_buf_ && illus_large_loaded_[cur]) {
        DrawBitmap2bpp(fb, w, h, kHeroImageX, kHeroImageY, IllusLarge(cur),
                       SCHEDULE_ILLUS_LARGE_W, SCHEDULE_ILLUS_LARGE_H);
    } else {
        DrawCenteredText(fb, w, h, kHeroImageX, kHeroImageY,
                         SCHEDULE_ILLUS_LARGE_W, SCHEDULE_ILLUS_LARGE_H,
                         task.name, manifest_.read_only ? &SourceHanSansSC_Regular_slim
                                                        : &SourceHanSansSC_Schedule_36, BLACK);
    }
    DrawRoundRect(fb, w, h, {14, kHeroY + 5, 66, 20}, 5, RED, RED, 0);
    DrawCenteredText(fb, w, h, 14, kHeroY + 5, 66, 20,
                     manifest_.read_only ? "作息安排" :
                     cur != manifest_.current_task_index ? "查看任务" : "现在做",
                     &SourceHanSansSC_Regular_slim, WHITE);

    DrawCenteredText(fb, w, h, kHeroTextX, kHeroY + 37, kHeroTextW, 48,
                     task.name, manifest_.read_only ? &SourceHanSansSC_Regular_slim
                                                    : &SourceHanSansSC_Schedule_36, BLACK);
    if (task.duration[0]) {
        DrawCenteredText(fb, w, h, kHeroTextX, kHeroY + 87, kHeroTextW, 22,
                         task.duration, &SourceHanSansSC_Regular_slim, BLACK);
    }

    if (!manifest_.read_only) {
        DrawProgressDots(fb, w, h);
    }
}

void ScheduleOverviewRenderer::DrawProgressDots(uint8_t* fb, int w, int h) {
    const int total = manifest_.task_count;
    if (total <= 0) return;
    const int done = DoneCount(manifest_);
    const int count = std::min(total, 10);
    const int spacing = 17;
    const int dots_w = (count - 1) * spacing + 10;
    const int start_x = kHeroTextX + std::max(0, (kHeroTextW - dots_w) / 2) + 5;
    const int center_y = kHeroY + 123;
    for (int i = 0; i < count; ++i) {
        const Point center = {start_x + i * spacing, center_y};
        if (i < done) DrawCircle(fb, w, center, 5, RED);
        else DrawCircleBorder(fb, w, center, 5, 1, BLACK);
    }
    char counter[32];
    snprintf(counter, sizeof(counter), "%d/%d", done, total);
    DrawCenteredText(fb, w, h, kHeroTextX, kHeroY + 133, kHeroTextW, 18,
                     counter, &SourceHanSansSC_Regular_slim, BLACK);
}

void ScheduleOverviewRenderer::DrawUpcomingSection(uint8_t* fb, int w, int h) {
    const int cur = GetVisibleTaskIndex();
    int card_index = 0;
    for (int i = cur + 1; i < manifest_.task_count && card_index < 3; ++i) {
        if (strcmp(manifest_.tasks[i].status, "done") == 0) continue;
        const schedule_task_t& task = manifest_.tasks[i];
        const int x = 10 + card_index * (kUpcomingW + kUpcomingGap);
        DrawRoundRect(fb, w, h, {x, kUpcomingY, kUpcomingW, kUpcomingH}, 7,
                      WHITE, BLACK, 1);

        if (illus_small_buf_ && illus_loaded_[i]) {
            const int image_x = x + (kUpcomingW - SCHEDULE_ILLUS_SMALL_W) / 2;
            DrawBitmap2bpp(fb, w, h, image_x, kUpcomingY + 2, IllusSmall(i),
                           SCHEDULE_ILLUS_SMALL_W, SCHEDULE_ILLUS_SMALL_H);
        }

        const int label_w = MeasureTextWidth(task.name, &SourceHanSansSC_Regular_slim);
        const int label_x = x + kUpcomingW - label_w - 5;
        const int label_y = kUpcomingY + 3;
        DrawCenteredText(fb, w, h, label_x, label_y, label_w, kUpcomingLabelH,
                         task.name, &SourceHanSansSC_Regular_slim, BLACK);
        ++card_index;
    }

    if (card_index == 0) {
        DrawRoundRect(fb, w, h, {10, kUpcomingY, w - 20, kUpcomingH}, 8,
                      WHITE, RED, 2);
        DrawCenteredText(fb, w, h, 10, kUpcomingY, w - 20, kUpcomingH,
                         cur < manifest_.task_count ? "没有后续任务" : "今天完成啦",
                         &SourceHanSansSC_Regular_slim, RED);
    }
}

void ScheduleOverviewRenderer::DrawFooter(uint8_t* fb, int w, int h) {
    FooterBar footer;
    footer.SetBounds(w, h);
    if (manifest_.task_count == 0) {
        footer.SetText(nullptr, nullptr, "双击 拉取");
    } else {
        footer.SetText("上/下 查看", "单击 播报", "双击 拉取");
    }
    footer.Draw(fb, w, h);
}

bool ScheduleOverviewRenderer::HandleInput(const ButtonEvent& event) {
    if (manifest_.task_count == 0 ||
        (event.type != ButtonEvent::kUpClick && event.type != ButtonEvent::kDownClick)) return false;

    const int visible = GetVisibleTaskIndex();
    const int delta = event.type == ButtonEvent::kUpClick ? -1 : 1;
    const int next = visible >= manifest_.task_count && delta > 0 ? 0 : visible + delta;
    if (next < 0 || next >= manifest_.task_count) return false;

    // Browsing does not change the active task used by TTS and the NAS.
    browsed_task_index_ = next == manifest_.current_task_index ? -1 : next;
    needs_full_refresh_ = true;
    ESP_LOGI("ScheduleOverview", "Browse task %d/%d (active=%d)",
             next + 1, manifest_.task_count, manifest_.current_task_index + 1);
    return true;
}

}  // namespace rawdraw
