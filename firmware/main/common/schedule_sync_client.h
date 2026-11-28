#ifndef SCHEDULE_SYNC_CLIENT_H
#define SCHEDULE_SYNC_CLIENT_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SCHEDULE_MAX_TASKS      32
#define SCHEDULE_MAX_NAME_LEN   48
#define SCHEDULE_MAX_TAGS_LEN   64
#define SCHEDULE_MAX_ILLUS_ID   48
#define SCHEDULE_ILLUS_SMALL_W  80
#define SCHEDULE_ILLUS_SMALL_H  80
#define SCHEDULE_ILLUS_SMALL_SIZE ((SCHEDULE_ILLUS_SMALL_W * SCHEDULE_ILLUS_SMALL_H * 2 + 7) / 8)
#define SCHEDULE_ILLUS_LARGE_W  168
#define SCHEDULE_ILLUS_LARGE_H  130
#define SCHEDULE_ILLUS_LARGE_SIZE ((SCHEDULE_ILLUS_LARGE_W * SCHEDULE_ILLUS_LARGE_H * 2 + 7) / 8)

typedef struct {
    int id;
    char name[SCHEDULE_MAX_NAME_LEN];
    char duration[16];
    char status[12];
    char tags[SCHEDULE_MAX_TAGS_LEN];
    char illus_id[SCHEDULE_MAX_ILLUS_ID];
    char illus_lg_id[SCHEDULE_MAX_ILLUS_ID];
    char illus_sha[65];
    char illus_lg_sha[65];
} schedule_task_t;

typedef struct {
    char date[16];
    char weekday[12];
    char child_name[SCHEDULE_MAX_NAME_LEN];
    int current_task_index;
    schedule_task_t tasks[SCHEDULE_MAX_TASKS];
    int task_count;
    int next_sync_seconds;
    bool read_only;
} schedule_manifest_t;

/**
 * Initialize the schedule sync client. Reads NAS URL from NVS (namespace "epaper", key "nas_url").
 * @return 0 on success, -1 if not configured.
 */
int schedule_sync_init(void);

/**
 * Check if schedule sync is configured.
 */
bool schedule_sync_is_configured(void);

/**
 * Fetch today's manifest from NAS.
 * @param out  Pointer to manifest struct to fill.
 * @return 0 on success, -1 on network error, 1 if no schedule today (204).
 */
int schedule_sync_fetch_manifest(schedule_manifest_t* out);

/**
 * Fetch illustration binary from NAS.
 * @param illus_id  Illustration identifier
 * @param width     Desired width (80 for small, 168 for large). Keep 2bpp widths divisible by 4.
 * @param height    Desired height (80 for small, 130 for large)
 * @param buf       Output buffer for 2bpp binary
 * @param buf_size  Buffer capacity in bytes
 * @return 0 on success, -1 on error.
 */
int schedule_sync_fetch_illustration(const char* illus_id, int width, int height,
                                     uint8_t* buf, int buf_size);

/**
 * Mark a task as done on the NAS.
 * @param task_id  Task ID from manifest.
 * @return 0 on success, -1 on error.
 */
int schedule_sync_mark_done(int task_id);

/**
 * Advance to the next task on the NAS (truncates current task's end time).
 * @return 0 on success, -1 on error.
 */
int schedule_sync_advance(void);

#ifdef __cplusplus
}
#endif

#endif
