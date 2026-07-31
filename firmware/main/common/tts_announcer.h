/**
 * @file tts_announcer.h
 * @brief NAS-based TTS announcer — downloads Ogg/Opus from NAS and plays via speaker.
 *
 * Uses the same NAS URL as schedule_sync_client (NVS namespace "epaper", key "nas_url")
 * or the build-time CONFIG_SCHEDULE_DEFAULT_NAS_URL fallback.
 *
 * Audio flow:
 *   POST /api/tts/v1/synthesize → Ogg/Opus → AudioService::PlaySound()
 */

#ifndef TTS_ANNOUNCER_H
#define TTS_ANNOUNCER_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize TTS announcer. Reads NAS URL from NVS.
 * @return 0 on success, -1 if NAS URL not configured.
 */
int tts_announcer_init(void);

/**
 * @brief Check if TTS announcer is configured and ready.
 */
bool tts_announcer_is_configured(void);

/**
 * @brief Synthesize and play text synchronously.
 *
 * Blocks until audio download + queue push completes (not until playback finishes).
 * Do NOT call from the UI task — use tts_announce_async() instead.
 *
 * @param text  UTF-8 text to announce (max ~200 chars for reasonable latency)
 * @return 0 on success, -1 on error
 */
int tts_announce(const char* text);

/**
 * @brief Synthesize and play text in a background FreeRTOS task.
 *
 * Safe to call from any context including UI task.
 * The task self-deletes after playback is queued.
 *
 * @param text  UTF-8 text to announce (copied internally)
 */
void tts_announce_async(const char* text);

#ifdef __cplusplus
}
#endif

#endif  // TTS_ANNOUNCER_H
