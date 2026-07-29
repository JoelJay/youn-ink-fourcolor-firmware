#ifndef RAWDRAW_SCHEDULE_SUMMARY_RENDERER_H
#define RAWDRAW_SCHEDULE_SUMMARY_RENDERER_H

#include "page_renderer.h"
#include "rawdraw/style.h"
#include "common/schedule_sync_client.h"

namespace rawdraw {

class ScheduleSummaryRenderer : public PageRenderer {
public:
    ScheduleSummaryRenderer();
    ~ScheduleSummaryRenderer() override;

    void Init(int width, int height) override;
    void Render(uint8_t* fb, int width, int height) override;
    bool HandleInput(const ButtonEvent& event) override;

    void SetManifest(const schedule_manifest_t& manifest);

private:
    schedule_manifest_t manifest_ = {};
    uint8_t* illus_small_buf_ = nullptr;
    bool illus_loaded_[SCHEDULE_MAX_TASKS] = {};
    uint8_t* IllusSmall(int index) { return illus_small_buf_ + index * SCHEDULE_ILLUS_SMALL_SIZE; }

    void DrawHeader(uint8_t* fb, int w, int h);
    void DrawStats(uint8_t* fb, int w, int h);
    void DrawStars(uint8_t* fb, int w, int h);
    void DrawTaskGrid(uint8_t* fb, int w, int h);
    void DrawNextTask(uint8_t* fb, int w, int h);
    void DrawFooter(uint8_t* fb, int w, int h);
};

}  // namespace rawdraw

#endif
