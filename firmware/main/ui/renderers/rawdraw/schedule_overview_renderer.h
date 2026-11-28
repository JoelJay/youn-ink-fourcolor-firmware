#ifndef RAWDRAW_SCHEDULE_OVERVIEW_RENDERER_H
#define RAWDRAW_SCHEDULE_OVERVIEW_RENDERER_H

#include "page_renderer.h"
#include "rawdraw/style.h"
#include "common/schedule_sync_client.h"
#include <memory>

namespace rawdraw {

class ScheduleOverviewRenderer : public PageRenderer {
public:
    ScheduleOverviewRenderer();
    ~ScheduleOverviewRenderer() override;

    void Init(int width, int height) override;
    void Render(uint8_t* fb, int width, int height) override;
    bool HandleInput(const ButtonEvent& event) override;

    void SetManifest(const schedule_manifest_t& manifest);
    void SetSyncFailed(bool failed) { sync_failed_ = failed; }
    const schedule_manifest_t& GetManifest() const { return manifest_; }
    int GetVisibleTaskIndex() const {
        return browsed_task_index_ >= 0 ? browsed_task_index_ : manifest_.current_task_index;
    }

    bool HasLargeIllustration(int index) const;
    bool HasSmallIllustration(int index) const;
    const uint8_t* GetLargeIllustrationData(int index) const;
    const uint8_t* GetSmallIllustrationData(int index) const;
    void SetLargeIllustration(int index, const char* illus_id, const uint8_t* data, size_t size);
    void SetSmallIllustration(int index, const char* illus_id, const uint8_t* data, size_t size);

private:
    schedule_manifest_t manifest_ = {};
    bool has_manifest_ = false;
    bool sync_failed_ = false;
    int browsed_task_index_ = -1;

    uint8_t* illus_small_buf_ = nullptr;
    uint8_t* illus_large_buf_ = nullptr;
    bool illus_large_loaded_[SCHEDULE_MAX_TASKS] = {};
    bool illus_loaded_[SCHEDULE_MAX_TASKS] = {};
    uint8_t* IllusSmall(int index) { return illus_small_buf_ + index * SCHEDULE_ILLUS_SMALL_SIZE; }
    const uint8_t* IllusSmall(int index) const { return illus_small_buf_ + index * SCHEDULE_ILLUS_SMALL_SIZE; }
    uint8_t* IllusLarge(int index) { return illus_large_buf_ + index * SCHEDULE_ILLUS_LARGE_SIZE; }
    const uint8_t* IllusLarge(int index) const { return illus_large_buf_ + index * SCHEDULE_ILLUS_LARGE_SIZE; }

    void DrawMainCard(uint8_t* fb, int w, int h);
    void DrawProgressDots(uint8_t* fb, int w, int h);
    void DrawUpcomingSection(uint8_t* fb, int w, int h);
    void DrawFooter(uint8_t* fb, int w, int h);
};

}  // namespace rawdraw

#endif
