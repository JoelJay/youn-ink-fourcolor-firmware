#ifndef RAWDRAW_SCHEDULE_DETAIL_RENDERER_H
#define RAWDRAW_SCHEDULE_DETAIL_RENDERER_H

#include "page_renderer.h"
#include "rawdraw/style.h"
#include "common/schedule_sync_client.h"

namespace rawdraw {

class ScheduleDetailRenderer : public PageRenderer {
public:
    ScheduleDetailRenderer();
    ~ScheduleDetailRenderer() override;

    void Init(int width, int height) override;
    void Render(uint8_t* fb, int width, int height) override;
    bool HandleInput(const ButtonEvent& event) override;

    void SetTask(const schedule_task_t& task);
    const schedule_task_t& GetTask() const { return task_; }

    using DoneCallback = void (*)(int task_id);
    void SetDoneCallback(DoneCallback cb) { done_cb_ = cb; }

private:
    schedule_task_t task_ = {};
    uint8_t* illus_large_ = nullptr;
    bool illus_loaded_ = false;
    bool button_pressed_ = false;
    DoneCallback done_cb_ = nullptr;

    void DrawHeader(uint8_t* fb, int w, int h);
    void DrawIllustration(uint8_t* fb, int w, int h);
    void DrawTaskInfo(uint8_t* fb, int w, int h);
    void DrawCompleteButton(uint8_t* fb, int w, int h);
};

}  // namespace rawdraw

#endif
