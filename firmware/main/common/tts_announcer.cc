/**
 * @file tts_announcer.cc
 * @brief Offline TTS announcer using the local LingTTS engine via WeatherSpeaker.
 */

#include "tts_announcer.h"

#include "audio_codec.h"
#include "board.h"
#include "weather_speaker.h"

#include <esp_log.h>
#include <string>

namespace {

constexpr char TAG[] = "tts_ann";
bool s_initialized = false;

}  // namespace

int tts_announcer_init(void) {
    s_initialized = true;
    ESP_LOGI(TAG, "Offline TTS announcer ready (LingTTS)");
    return 0;
}

bool tts_announcer_is_configured(void) {
    return s_initialized;
}

int tts_announce(const char* text) {
    if (!s_initialized || !text || text[0] == '\0') {
        return -1;
    }

    AudioCodec* codec = Board::GetInstance().GetAudioCodec();
    if (codec != nullptr && codec->output_volume() <= 0) {
        ESP_LOGI(TAG, "Volume is 0; skipping schedule TTS");
        return 0;
    }

    ink::WeatherSpeaker::GetInstance().Speak(std::string(text));
    return 0;
}

void tts_announce_async(const char* text) {
    (void)tts_announce(text);
}

void tts_announcer_stop(void) {
    ink::WeatherSpeaker::GetInstance().Stop();
}
