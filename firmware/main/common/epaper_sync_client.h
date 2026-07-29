/**
 * @file epaper_sync_client.h
 * @brief NAS e-paper sync client — Phase B device-pull implementation.
 *
 * Fetches manifest from NAS, downloads BWRY frame if changed,
 * verifies integrity, displays on screen, and sends ACK.
 *
 * Runs in its own FreeRTOS task to avoid blocking UI/buttons.
 *
 * NVS keys (namespace "epaper"):
 *   nas_url     — NAS base URL, e.g. "http://192.168.1.100:8000"
 *   device_uid  — Wi-Fi MAC or custom UID
 *   token       — per-device bearer token
 *   sync_sec    — sync interval override from NAS
 *   last_ver    — last successful content_version
 *   last_sha    — last successful SHA-256 (first 32 chars)
 */

#ifndef EPAPER_SYNC_CLIENT_H
#define EPAPER_SYNC_CLIENT_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define EPAPER_FRAME_SIZE       30000
#define EPAPER_FRAME_WIDTH      400
#define EPAPER_FRAME_HEIGHT     300

typedef enum {
    EPAPER_SYNC_IDLE = 0,
    EPAPER_SYNC_CONNECTING_WIFI,
    EPAPER_SYNC_FETCHING_MANIFEST,
    EPAPER_SYNC_NO_CHANGE,
    EPAPER_SYNC_DOWNLOADING,
    EPAPER_SYNC_VERIFYING,
    EPAPER_SYNC_SAVING,
    EPAPER_SYNC_REFRESHING_DISPLAY,
    EPAPER_SYNC_ACKING,
    EPAPER_SYNC_PREPARING_SLEEP,
    EPAPER_SYNC_DEEP_SLEEP,
    EPAPER_SYNC_ERROR,
} epaper_sync_state_t;

typedef struct {
    int frame_id;
    int content_version;
    int file_size;
    int next_sync_seconds;
    char sha256[65];
    char image_url[128];
} epaper_manifest_t;

/**
 * @brief Initialize the sync client.
 *
 * Reads NAS URL, device UID and token from NVS.
 * Does NOT start the sync task — call epaper_sync_start() after WiFi connects.
 *
 * @return 0 on success, -1 if NAS URL is not configured.
 */
int epaper_sync_init(void);

/**
 * @brief Start a one-shot sync cycle in a FreeRTOS task.
 *
 * Safe to call multiple times; only one sync runs at a time.
 * After sync completes (success or failure), the task self-deletes.
 */
void epaper_sync_start(void);

/**
 * @brief Get the current sync state.
 */
epaper_sync_state_t epaper_sync_get_state(void);

/**
 * @brief Check if a sync is currently in progress.
 */
bool epaper_sync_is_running(void);

/**
 * @brief Get the last error message (empty if no error).
 */
const char* epaper_sync_get_error(void);

/**
 * @brief Get the recommended next sync interval in seconds.
 *
 * Returns the value from the last manifest, or the NVS default.
 */
int epaper_sync_get_interval_seconds(void);

/**
 * @brief Check if NAS sync is configured (has URL + UID).
 */
bool epaper_sync_is_configured(void);

/**
 * @brief Callback invoked when a new frame has been saved to SPIFFS.
 *
 * @param photo_id  ID string used in photo_save (e.g. "nas18")
 */
typedef void (*epaper_frame_ready_cb_t)(const char* photo_id);

/**
 * @brief Set a callback for frame-ready notification.
 *
 * Called from the sync FreeRTOS task context after photo_save succeeds.
 * The callback should be lightweight (e.g. post an event or set a flag).
 */
void epaper_sync_set_frame_callback(epaper_frame_ready_cb_t cb);

/**
 * @brief Callback invoked when sync cycle is complete and device should sleep.
 *
 * @param next_sync_seconds  Recommended seconds until next sync.
 */
typedef void (*epaper_sync_done_cb_t)(int next_sync_seconds);

/**
 * @brief Set a callback for sync-complete notification.
 *
 * Called after ACK is sent. The callback should schedule deep sleep.
 */
void epaper_sync_set_done_callback(epaper_sync_done_cb_t cb);

#ifdef __cplusplus
}
#endif

#endif  // EPAPER_SYNC_CLIENT_H
