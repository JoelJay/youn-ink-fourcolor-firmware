/*
 * Host regression test for PhotoGalleryRenderer:
 *   c++ -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined \
 *     -I tests/stubs -I main -I main/rawdraw -I main/ui/renderers/rawdraw \
 *     tests/photo_gallery_test.cc main/ui/renderers/rawdraw/photo_gallery.cc \
 *     -o /tmp/photo_gallery_test && /tmp/photo_gallery_test
 */

#include "ui/renderers/rawdraw/photo_gallery.h"
#include "common/photo_storage.h"
#include "rawdraw/components/footer_bar.h"
#include "rawdraw/layout_utils.h"
#include "rawdraw/rawdraw.h"
#include "rawdraw/style.h"
#include "rawdraw/theme.h"

#include <cassert>
#include <cstring>
#include <ctime>
#include <iostream>
#include <string>
#include <vector>

int g_host_esp_logw_count = 0;

// Dummy fonts referenced by photo_gallery.cc
const lv_font_t SourceHanSansSC_Regular_slim = {
    nullptr, nullptr, 16, 0, 0, 0, 0, 0, 0, nullptr, nullptr, nullptr};
const lv_font_t SourceHanSansSC_Medium_slim = {
    nullptr, nullptr, 18, 0, 0, 0, 0, 0, 0, nullptr, nullptr, nullptr};
const lv_font_t font_zectrix_16_1 = {
    nullptr, nullptr, 16, 0, 0, 0, 0, 0, 0, nullptr, nullptr, nullptr};

namespace {

struct DrawnTextCall {
    int x = 0;
    int y = 0;
    std::string text;
    const lv_font_t* font = nullptr;
    rawdraw::Color color = rawdraw::BLACK;
};

struct DrawnFooterCall {
    std::string left;
    std::string center;
    std::string right;
    bool has_left = false;
    bool has_center = false;
    bool has_right = false;
};

std::vector<DrawnTextCall> g_drawn_texts;
std::vector<rawdraw::Rect> g_drawn_round_rects;
std::vector<DrawnFooterCall> g_drawn_footers;
int g_pixels_set = 0;

std::vector<PhotoInfo> g_mock_photos;
std::vector<uint8_t> g_mock_photo_bytes;
int g_mock_photo_load_override = -2;  // -2 means return g_mock_photo_bytes

void ResetRenderCapture() {
    g_drawn_texts.clear();
    g_drawn_round_rects.clear();
    g_drawn_footers.clear();
    g_pixels_set = 0;
    g_host_esp_logw_count = 0;
}

bool HasDrawnText(const std::string& needle) {
    for (const auto& call : g_drawn_texts) {
        if (call.text == needle) return true;
    }
    return false;
}

bool AnyDrawnTextContains(const std::string& needle) {
    for (const auto& call : g_drawn_texts) {
        if (call.text.find(needle) != std::string::npos) return true;
    }
    return false;
}

PhotoInfo MakePhoto(const char* id, const char* title, const char* date,
                    const char* location, const char* body,
                    uint16_t width, uint16_t height, uint32_t file_size) {
    PhotoInfo info = {};
    strncpy(info.id, id, sizeof(info.id) - 1);
    strncpy(info.title, title, sizeof(info.title) - 1);
    strncpy(info.date, date, sizeof(info.date) - 1);
    strncpy(info.location, location, sizeof(info.location) - 1);
    strncpy(info.body, body, sizeof(info.body) - 1);
    info.width = width;
    info.height = height;
    info.file_size = file_size;
    return info;
}

}  // namespace

// ============================================================
// Mock photo_storage C API
// ============================================================

int photo_get_count(void) {
    return static_cast<int>(g_mock_photos.size());
}

int photo_get_by_index(int index, PhotoInfo* out) {
    if (!out || index < 0 || index >= static_cast<int>(g_mock_photos.size())) return -1;
    *out = g_mock_photos[index];
    return 0;
}

int photo_load(const char* id, uint8_t* out_buffer, uint32_t max_size) {
    (void)id;
    if (!out_buffer) return -1;
    if (g_mock_photo_load_override != -2) {
        return g_mock_photo_load_override;
    }
    if (g_mock_photo_bytes.empty()) return -1;
    const size_t copy_len = std::min<size_t>(max_size, g_mock_photo_bytes.size());
    memcpy(out_buffer, g_mock_photo_bytes.data(), copy_len);
    return static_cast<int>(copy_len);
}

int photo_delete(const char* id) {
    for (auto it = g_mock_photos.begin(); it != g_mock_photos.end(); ++it) {
        if (strcmp(it->id, id) == 0) {
            g_mock_photos.erase(it);
            return 0;
        }
    }
    return -1;
}

// ============================================================
// Mock rawdraw primitives & components
// ============================================================

namespace rawdraw {

int MeasureTextWidth(const char* text, const lv_font_t* font) {
    if (!text || !font) return 0;
    const int cjk_w = (font == &SourceHanSansSC_Medium_slim) ? 18 : 16;
    const int ascii_w = (font == &SourceHanSansSC_Medium_slim) ? 9 : 8;
    int total = 0;
    const char* p = text;
    while (*p) {
        uint32_t ch = utf8_next(&p);
        if (ch == 0) break;
        total += (ch < 0x80) ? ascii_w : cjk_w;
    }
    return total;
}

int InkCenteredTextTopY(const lv_font_t* font, const char* text, int center_y, int visual_offset) {
    (void)text;
    const int lh = font ? font->line_height : 16;
    return center_y - lh / 2 + visual_offset;
}

int InkCenteredTextTopYInBox(const lv_font_t* font, const char* text,
                             int box_top, int box_height, int visual_offset) {
    (void)text;
    const int lh = font ? font->line_height : 16;
    return box_top + (box_height - lh) / 2 + visual_offset;
}

ThemeManager& ThemeManager::Get() {
    static ThemeManager instance;
    return instance;
}

PaintStyle ThemeManager::Style(ThemeToken token) const {
    (void)token;
    return PaintStyle{};
}

PaintStyle ThemeManager::Component(ComponentRole role) const {
    (void)role;
    return PaintStyle{};
}

Color ThemeManager::ColorFor(ThemeToken token) const {
    (void)token;
    return BLACK;
}

void set_pixel(uint8_t* fb, int width, int x, int y, Color color) {
    (void)fb;
    (void)width;
    (void)x;
    (void)y;
    (void)color;
    ++g_pixels_set;
}

void DrawRectBorder(uint8_t* fb, int width, const Rect& r, int thickness, Color color) {
    (void)fb; (void)width; (void)r; (void)thickness; (void)color;
}

void DrawHLine(uint8_t* fb, int width, int y, int x1, int x2, Color color) {
    (void)fb; (void)width; (void)y; (void)x1; (void)x2; (void)color;
}

void DrawLine(uint8_t* fb, int width, const Point& p1, const Point& p2, Color color) {
    (void)fb; (void)width; (void)p1; (void)p2; (void)color;
}

void DrawStyledRect(uint8_t* fb, int width, const Rect& r, const PaintStyle& style) {
    (void)fb; (void)width; (void)r; (void)style;
}

void DrawStyledRoundRect(uint8_t* fb, int width, int height, const Rect& r, int radius,
                         const PaintStyle& style) {
    (void)fb; (void)width; (void)height; (void)radius; (void)style;
    g_drawn_round_rects.push_back(r);
}

void DrawText(uint8_t* fb, int width, int x, int y, const char* text,
              const lv_font_t* font, Color color, int height) {
    (void)fb; (void)width; (void)height;
    g_drawn_texts.push_back({x, y, text ? text : "", font, color});
}

void DrawStyledText(uint8_t* fb, int width, int x, int y, const char* text,
                    const lv_font_t* font, const PaintStyle& style, int height_limit) {
    (void)fb; (void)width; (void)height_limit;
    g_drawn_texts.push_back({x, y, text ? text : "", font, style.fg});
}

FooterBar::FooterBar()
    : bounds_{0, Style::kScreenHeight - Style::kFooterBarHeight, Style::kScreenWidth, Style::kFooterBarHeight},
      font_(&SourceHanSansSC_Regular_slim),
      left_text_(nullptr),
      center_text_(nullptr),
      right_text_(nullptr),
      inverted_(false) {}

void FooterBar::SetBounds(int screen_width, int screen_height) {
    bounds_ = {0, screen_height - Style::kFooterBarHeight, screen_width, Style::kFooterBarHeight};
}

void FooterBar::SetText(const char* left, const char* center, const char* right) {
    left_text_ = left;
    center_text_ = center;
    right_text_ = right;
}

void FooterBar::Draw(uint8_t* fb, int width, int height) const {
    (void)fb; (void)width; (void)height;
    DrawnFooterCall call;
    call.has_left = (left_text_ != nullptr && left_text_[0] != '\0');
    call.has_center = (center_text_ != nullptr && center_text_[0] != '\0');
    call.has_right = (right_text_ != nullptr && right_text_[0] != '\0');
    if (call.has_left) call.left = left_text_;
    if (call.has_center) call.center = center_text_;
    if (call.has_right) call.right = right_text_;
    g_drawn_footers.push_back(call);
}

}  // namespace rawdraw

// ============================================================
// Tests
// ============================================================

static void TestEmptyGalleryInputAndCopy() {
    g_mock_photos.clear();
    g_mock_photo_bytes.clear();
    g_mock_photo_load_override = -2;

    rawdraw::PhotoGalleryRenderer renderer;
    renderer.Init(Style::kScreenWidth, Style::kScreenHeight);
    assert(renderer.GetPhotoCount() == 0);
    assert(!renderer.IsFullscreenMode());

    // Pressing BOOT on an empty gallery must be ignored and stay in memory card mode.
    assert(!renderer.HandleInput({rawdraw::ButtonEvent::kBootClick}));
    assert(!renderer.IsFullscreenMode());
    assert(!renderer.HandleInput({rawdraw::ButtonEvent::kBootDoubleClick}));
    assert(!renderer.IsDeleteDialogOpen());

    uint8_t fb[16] = {};
    ResetRenderCapture();
    renderer.Render(fb, Style::kScreenWidth, Style::kScreenHeight);

    assert(HasDrawnText("暂无回忆"));
    assert(!AnyDrawnTextContains("/api/push_memory"));
    assert(AnyDrawnTextContains("WiFi"));
    assert(HasDrawnText("无图片"));

    assert(g_drawn_footers.size() == 1);
    assert(!g_drawn_footers[0].has_left);
    assert(!g_drawn_footers[0].has_right);
    assert(g_drawn_footers[0].left != "UP上一张");
    assert(g_drawn_footers[0].right != "BOOT看详情");
}

static void TestDynamicBodyLineBounds() {
    // 400x300 screen geometry:
    // card_y = 36, card_h = 240, meta_block_h = 44 -> meta_y = 220
    // kBodyLineStep = 23, Style::kSpacingMD = 8 -> ceiling = 212
    constexpr int kMetaY = 220;
    constexpr int kBodyLineStep = 23;

    // 1-line title: y = 36 + 20 + 32 + 26 + 4 = 118 -> (212 - 118) / 23 = 4
    assert(rawdraw::PhotoGalleryRenderer::ComputeMaxBodyLines(118, kMetaY, kBodyLineStep) == 4);
    // 2-line title: y = 36 + 20 + 32 + 52 + 4 = 144 -> (212 - 144) / 23 = 2
    assert(rawdraw::PhotoGalleryRenderer::ComputeMaxBodyLines(144, kMetaY, kBodyLineStep) == 2);
    // Exhausted budget clamps to 0
    assert(rawdraw::PhotoGalleryRenderer::ComputeMaxBodyLines(212, kMetaY, kBodyLineStep) == 0);
    assert(rawdraw::PhotoGalleryRenderer::ComputeMaxBodyLines(240, kMetaY, kBodyLineStep) == 0);

    // End-to-end render check with a 2-line title and a very long body:
    // every body line must stay strictly above meta_y (220).
    g_mock_photos.clear();
    g_mock_photos.push_back(MakePhoto(
        "p1",
        "这是一个非常长而且一定会换行成两行的标题文本",
        "2024-01-02",
        "",
        "这是一段非常非常非常长的回忆文案，用来测试在两行标题的情况下正文不会和底部元信息框发生重叠或溢出到元信息区域中去。",
        8, 8, 8));
    g_mock_photo_bytes.assign(8, 0xFF);
    g_mock_photo_load_override = -2;

    rawdraw::PhotoGalleryRenderer renderer;
    renderer.Init(Style::kScreenWidth, Style::kScreenHeight);

    uint8_t fb[16] = {};
    ResetRenderCapture();
    renderer.Render(fb, Style::kScreenWidth, Style::kScreenHeight);

    // Shared default location fallback must be PHOTO_DEFAULT_LOCATION ("未知地点")
    assert(HasDrawnText(PHOTO_DEFAULT_LOCATION));
    assert(!HasDrawnText("地点未知"));

    // All non-meta text lines inside the left card must sit above meta_y - Style::kSpacingMD
    // (meta date/location texts are drawn at y >= meta_y).
    int body_lines_drawn = 0;
    for (const auto& call : g_drawn_texts) {
        if (call.font == &SourceHanSansSC_Regular_slim && call.y >= 130 && call.y < kMetaY) {
            assert(call.y + call.font->line_height <= kMetaY - Style::kSpacingMD);
            ++body_lines_drawn;
        }
    }
    assert(body_lines_drawn == 2);

    // Tight height where max_body_lines == 0 must render cleanly without crashing in WrapText.
    ResetRenderCapture();
    renderer.Render(fb, Style::kScreenWidth, 200);

    // 1-line title should allow up to 4 body lines, all strictly above meta_y - Style::kSpacingMD.
    g_mock_photos.clear();
    g_mock_photos.push_back(MakePhoto(
        "p2",
        "短标题",
        "2024-01-02",
        "杭州",
        "这是一段非常非常非常长的回忆文案，用来测试在一行标题的情况下正文最多显示四行并且绝对不会和底部元信息框发生重叠。",
        8, 8, 8));
    renderer.RefreshPhotoList();
    ResetRenderCapture();
    renderer.Render(fb, Style::kScreenWidth, Style::kScreenHeight);
    assert(HasDrawnText("杭州"));
    int one_line_title_body_count = 0;
    for (const auto& call : g_drawn_texts) {
        if (call.font == &SourceHanSansSC_Regular_slim && call.y >= 110 && call.y < kMetaY) {
            assert(call.y + call.font->line_height <= kMetaY - Style::kSpacingMD);
            ++one_line_title_body_count;
        }
    }
    assert(one_line_title_body_count == 4);
}

static void TestPhotoLoadFailureFeedbackAndFullscreenExitHint() {
    g_mock_photos.clear();
    g_mock_photos.push_back(MakePhoto("bad1", "测试", "2024-05-01", "北京", "内容", 16, 16, 64));
    g_mock_photo_bytes.clear();
    g_mock_photo_load_override = -1;  // Simulate photo_load failure

    rawdraw::PhotoGalleryRenderer renderer;
    renderer.Init(Style::kScreenWidth, Style::kScreenHeight);

    uint8_t fb[16] = {};
    ResetRenderCapture();
    renderer.Render(fb, Style::kScreenWidth, Style::kScreenHeight);
    assert(HasDrawnText("图片加载失败"));
    assert(g_host_esp_logw_count >= 1);

    // Invalid dimensions (width=0)
    g_mock_photos[0].width = 0;
    g_mock_photo_load_override = 64;
    renderer.RefreshPhotoList();
    ResetRenderCapture();
    renderer.Render(fb, Style::kScreenWidth, Style::kScreenHeight);
    assert(HasDrawnText("图片加载失败"));
    assert(g_host_esp_logw_count >= 1);

    // Invalid/truncated image format (bytes_read too small for 1bpp or 2bpp)
    g_mock_photos[0].width = 400;
    g_mock_photos[0].height = 300;
    g_mock_photos[0].file_size = 64;
    g_mock_photo_load_override = 10;
    renderer.RefreshPhotoList();
    ResetRenderCapture();
    renderer.Render(fb, Style::kScreenWidth, Style::kScreenHeight);
    assert(HasDrawnText("图片加载失败"));
    assert(g_host_esp_logw_count >= 1);

    // Enter fullscreen on failed photo load -> must show both error and BOOT返回 hint,
    // and BOOT click must return to memory card mode.
    g_mock_photo_load_override = -1;
    assert(renderer.HandleInput({rawdraw::ButtonEvent::kBootClick}));
    assert(renderer.IsFullscreenMode());

    ResetRenderCapture();
    renderer.Render(fb, Style::kScreenWidth, Style::kScreenHeight);
    assert(HasDrawnText("无法加载照片"));
    assert(HasDrawnText("BOOT返回"));

    assert(renderer.HandleInput({rawdraw::ButtonEvent::kBootClick}));
    assert(!renderer.IsFullscreenMode());
}

static void TestBadgeSelection() {
    struct tm valid_now = {};
    valid_now.tm_year = 2026 - 1900;
    valid_now.tm_mon = 4;   // May (0-based)
    valid_now.tm_mday = 12;

    assert(std::string(rawdraw::PhotoGalleryRenderer::SelectBadgeText("2024-05-12", &valid_now)) == "往年今日");
    assert(std::string(rawdraw::PhotoGalleryRenderer::SelectBadgeText("2023/05/12", &valid_now)) == "往年今日");
    assert(std::string(rawdraw::PhotoGalleryRenderer::SelectBadgeText("2024-05-13", &valid_now)) == "回忆相册");
    assert(std::string(rawdraw::PhotoGalleryRenderer::SelectBadgeText("", &valid_now)) == "回忆相册");
    assert(std::string(rawdraw::PhotoGalleryRenderer::SelectBadgeText("日期未知", &valid_now)) == "回忆相册");

    // Uninitialized RTC clock (year < 2020) must fall back to neutral badge even if month/day match.
    struct tm uninit_now = {};
    uninit_now.tm_year = 1970 - 1900;
    uninit_now.tm_mon = 0;   // Jan
    uninit_now.tm_mday = 1;
    assert(std::string(rawdraw::PhotoGalleryRenderer::SelectBadgeText("2024-01-01", &uninit_now)) == "回忆相册");
    assert(std::string(rawdraw::PhotoGalleryRenderer::SelectBadgeText("2024-01-01", nullptr)) == "回忆相册");

    // End-to-end Render() check for matching today's month/day vs non-matching date
    const time_t now = time(nullptr);
    struct tm local_now = {};
    if (localtime_r(&now, &local_now) != nullptr && (local_now.tm_year + 1900) >= 2020) {
        char matching_date[32] = {};
        snprintf(matching_date, sizeof(matching_date), "2023-%02d-%02d",
                 local_now.tm_mon + 1, local_now.tm_mday);
        const int other_day = (local_now.tm_mday == 1) ? 2 : 1;
        char non_matching_date[32] = {};
        snprintf(non_matching_date, sizeof(non_matching_date), "2023-%02d-%02d",
                 local_now.tm_mon + 1, other_day);

        g_mock_photos.clear();
        g_mock_photos.push_back(MakePhoto("b1", "纪念日", matching_date, "成都", "正文", 8, 8, 8));
        g_mock_photo_bytes.assign(8, 0xFF);
        g_mock_photo_load_override = -2;

        rawdraw::PhotoGalleryRenderer renderer;
        renderer.Init(Style::kScreenWidth, Style::kScreenHeight);
        uint8_t fb[16] = {};
        ResetRenderCapture();
        renderer.Render(fb, Style::kScreenWidth, Style::kScreenHeight);
        assert(HasDrawnText("往年今日"));
        assert(!HasDrawnText("回忆相册"));

        g_mock_photos[0] = MakePhoto("b2", "普通一天", non_matching_date, "成都", "正文", 8, 8, 8);
        renderer.RefreshPhotoList();
        ResetRenderCapture();
        renderer.Render(fb, Style::kScreenWidth, Style::kScreenHeight);
        assert(HasDrawnText("回忆相册"));
        assert(!HasDrawnText("往年今日"));
    }
}

static void TestPopulatedNavigationAndSlideshow() {
    g_mock_photos.clear();
    g_mock_photos.push_back(MakePhoto("a1", "第一张", "2024-03-01", "上海", "一", 8, 8, 8));
    g_mock_photos.push_back(MakePhoto("a2", "第二张", "2024-03-02", "深圳", "二", 8, 8, 8));
    g_mock_photo_bytes.assign(8, 0xAA);
    g_mock_photo_load_override = -2;

    rawdraw::PhotoGalleryRenderer renderer;
    renderer.Init(Style::kScreenWidth, Style::kScreenHeight);
    assert(renderer.GetPhotoCount() == 2);
    assert(renderer.GetSelectedIndex() == 0);

    // DOWN / UP navigation
    assert(renderer.HandleInput({rawdraw::ButtonEvent::kDownClick}));
    assert(renderer.GetSelectedIndex() == 1);
    assert(renderer.HandleInput({rawdraw::ButtonEvent::kUpClick}));
    assert(renderer.GetSelectedIndex() == 0);

    // Slideshow SelectNext with wrap
    assert(renderer.SelectNext(true));
    assert(renderer.GetSelectedIndex() == 1);
    assert(renderer.SelectNext(true));
    assert(renderer.GetSelectedIndex() == 0);

    // Double-click opens delete dialog, BOOT on default (cancel) closes it
    assert(renderer.HandleInput({rawdraw::ButtonEvent::kBootDoubleClick}));
    assert(renderer.IsDeleteDialogOpen());
    assert(renderer.HandleInput({rawdraw::ButtonEvent::kBootClick}));
    assert(!renderer.IsDeleteDialogOpen());
    assert(renderer.GetPhotoCount() == 2);
}

int main() {
    TestEmptyGalleryInputAndCopy();
    TestDynamicBodyLineBounds();
    TestPhotoLoadFailureFeedbackAndFullscreenExitHint();
    TestBadgeSelection();
    TestPopulatedNavigationAndSlideshow();
    std::cout << "PhotoGalleryRenderer host tests passed\n";
    return 0;
}
