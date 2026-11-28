/**
 * @file tts_announcer.h
 * @brief Offline TTS announcer — synthesizes Chinese speech via local LingTTS.
 *
 * Delegates synthesis and playback to ink::WeatherSpeaker ("小林" voice)
 * using the on-flash lingtts_model / lingtts_fe partitions; no NAS or
 * network connection is required.
 */

#ifndef TTS_ANNOUNCER_H
#define TTS_ANNOUNCER_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize offline TTS announcer.
 * @return 0 on success
 */
int tts_announcer_init(void);

/**
 * @brief Check if offline TTS announcer is initialized and ready.
 */
bool tts_announcer_is_configured(void);

/**
 * @brief Queue text for local LingTTS synthesis and playback.
 *
 * Delegates to WeatherSpeaker::Speak(), which synthesizes asynchronously on
 * its worker task and interrupts any previous announcement.
 *
 * @param text  UTF-8 text to announce
 * @return 0 on success, -1 on error
 */
int tts_announce(const char* text);

/**
 * @brief Synthesize and play text asynchronously via local LingTTS.
 *
 * Safe to call from any context including UI task.
 *
 * @param text  UTF-8 text to announce
 */
void tts_announce_async(const char* text);

/**
 * @brief Stop any ongoing or queued offline TTS announcement.
 */
void tts_announcer_stop(void);

#ifdef __cplusplus
}
#endif

#endif  // TTS_ANNOUNCER_H
