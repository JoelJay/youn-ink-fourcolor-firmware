#include "voice_command.h"

#include <cstdio>
#include <cstring>
#include <vector>

#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <nvs_flash.h>

#include "application.h"
#include "schedule_sync_client.h"
#include "tts_announcer.h"

static const char* TAG = "voice_cmd";
static const char* NVS_NAMESPACE = "epaper";
static const int RECORD_DURATION_MS = 2500;
static const int SAMPLE_RATE = 16000;
static const int HTTP_TIMEOUT_MS = 20000;
static const size_t RESPONSE_BUF_SIZE = 1024;

static char s_nas_url[128] = {0};

typedef struct {
    uint8_t* buf;
    int len;
    int cap;
} http_dl_ctx_t;

static esp_err_t http_event_handler(esp_http_client_event_t* evt) {
    if (evt->event_id == HTTP_EVENT_ON_DATA && evt->user_data) {
        http_dl_ctx_t* ctx = static_cast<http_dl_ctx_t*>(evt->user_data);
        int space = ctx->cap - ctx->len;
        if (space > 0) {
            int copy = (evt->data_len < space) ? evt->data_len : space;
            memcpy(ctx->buf + ctx->len, evt->data, copy);
            ctx->len += copy;
        }
    }
    return ESP_OK;
}

int voice_command_init(void) {
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs);
    if (err == ESP_OK) {
        size_t len = sizeof(s_nas_url);
        if (nvs_get_str(nvs, "nas_url", s_nas_url, &len) == ESP_OK && len >= 8) {
            nvs_close(nvs);
            ESP_LOGI(TAG, "Voice command ready, NAS=%s", s_nas_url);
            return 0;
        }
        nvs_close(nvs);
    }

#ifdef CONFIG_SCHEDULE_DEFAULT_NAS_URL
    strncpy(s_nas_url, CONFIG_SCHEDULE_DEFAULT_NAS_URL, sizeof(s_nas_url) - 1);
    ESP_LOGI(TAG, "Voice command using build-time NAS: %s", s_nas_url);
    return 0;
#else
    ESP_LOGW(TAG, "NAS URL not configured for voice command");
    return -1;
#endif
}

bool voice_command_is_configured(void) {
    return s_nas_url[0] != '\0';
}

static void write_wav_header(uint8_t* buf, int data_len) {
    int file_size = 36 + data_len;
    memcpy(buf, "RIFF", 4);
    buf[4] = file_size & 0xFF;
    buf[5] = (file_size >> 8) & 0xFF;
    buf[6] = (file_size >> 16) & 0xFF;
    buf[7] = (file_size >> 24) & 0xFF;
    memcpy(buf + 8, "WAVE", 4);
    memcpy(buf + 12, "fmt ", 4);
    buf[16] = 16; buf[17] = 0; buf[18] = 0; buf[19] = 0;  // chunk size
    buf[20] = 1; buf[21] = 0;   // PCM format
    buf[22] = 1; buf[23] = 0;   // mono
    buf[24] = (SAMPLE_RATE) & 0xFF;
    buf[25] = (SAMPLE_RATE >> 8) & 0xFF;
    buf[26] = (SAMPLE_RATE >> 16) & 0xFF;
    buf[27] = (SAMPLE_RATE >> 24) & 0xFF;
    int byte_rate = SAMPLE_RATE * 2;
    buf[28] = byte_rate & 0xFF;
    buf[29] = (byte_rate >> 8) & 0xFF;
    buf[30] = (byte_rate >> 16) & 0xFF;
    buf[31] = (byte_rate >> 24) & 0xFF;
    buf[32] = 2; buf[33] = 0;   // block align
    buf[34] = 16; buf[35] = 0;  // bits per sample
    memcpy(buf + 36, "data", 4);
    buf[40] = data_len & 0xFF;
    buf[41] = (data_len >> 8) & 0xFF;
    buf[42] = (data_len >> 16) & 0xFF;
    buf[43] = (data_len >> 24) & 0xFF;
}

static int record_audio(uint8_t** out_wav, int* out_len) {
    auto& audio = Application::GetInstance().GetAudioService();
    const int total_samples = SAMPLE_RATE * RECORD_DURATION_MS / 1000;
    const int chunk_samples = SAMPLE_RATE * 20 / 1000;  // 20ms chunks
    const int num_chunks = total_samples / chunk_samples;
    const int pcm_bytes = total_samples * 2;
    const int wav_size = 44 + pcm_bytes;

    uint8_t* wav_buf = static_cast<uint8_t*>(
        heap_caps_malloc(wav_size, MALLOC_CAP_SPIRAM));
    if (!wav_buf) {
        ESP_LOGE(TAG, "Failed to allocate WAV buffer (%d bytes)", wav_size);
        return -1;
    }

    ESP_LOGI(TAG, "Recording %d ms at %d Hz...", RECORD_DURATION_MS, SAMPLE_RATE);

    int16_t* pcm_ptr = reinterpret_cast<int16_t*>(wav_buf + 44);
    int samples_written = 0;

    for (int i = 0; i < num_chunks && samples_written < total_samples; ++i) {
        std::vector<int16_t> chunk;
        if (!audio.ReadAudioData(chunk, SAMPLE_RATE, chunk_samples)) {
            ESP_LOGW(TAG, "ReadAudioData failed at chunk %d", i);
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        int to_copy = chunk.size();
        if (samples_written + to_copy > total_samples) {
            to_copy = total_samples - samples_written;
        }
        memcpy(pcm_ptr + samples_written, chunk.data(), to_copy * sizeof(int16_t));
        samples_written += to_copy;
    }

    int actual_pcm_bytes = samples_written * 2;
    write_wav_header(wav_buf, actual_pcm_bytes);

    *out_wav = wav_buf;
    *out_len = 44 + actual_pcm_bytes;
    ESP_LOGI(TAG, "Recording complete: %d samples, %d bytes WAV", samples_written, *out_len);
    return 0;
}

static int send_audio_to_nas(const uint8_t* wav_data, int wav_len) {
    char url[256];
    snprintf(url, sizeof(url), "%s/api/voice/v1/command", s_nas_url);

    // multipart/form-data boundary
    static const char* BOUNDARY = "----VoiceCmdBoundary7x8y9z";
    static const char* PART_HEADER =
        "------VoiceCmdBoundary7x8y9z\r\n"
        "Content-Disposition: form-data; name=\"audio\"; filename=\"cmd.wav\"\r\n"
        "Content-Type: audio/wav\r\n\r\n";
    static const char* PART_FOOTER = "\r\n------VoiceCmdBoundary7x8y9z--\r\n";

    int header_len = strlen(PART_HEADER);
    int footer_len = strlen(PART_FOOTER);
    int body_len = header_len + wav_len + footer_len;

    uint8_t* body = static_cast<uint8_t*>(
        heap_caps_malloc(body_len, MALLOC_CAP_SPIRAM));
    if (!body) {
        ESP_LOGE(TAG, "Failed to allocate HTTP body (%d bytes)", body_len);
        return -1;
    }

    memcpy(body, PART_HEADER, header_len);
    memcpy(body + header_len, wav_data, wav_len);
    memcpy(body + header_len + wav_len, PART_FOOTER, footer_len);

    uint8_t* resp_buf = static_cast<uint8_t*>(
        heap_caps_malloc(RESPONSE_BUF_SIZE, MALLOC_CAP_SPIRAM));
    if (!resp_buf) {
        heap_caps_free(body);
        return -1;
    }

    http_dl_ctx_t ctx = {resp_buf, 0, static_cast<int>(RESPONSE_BUF_SIZE - 1)};

    esp_http_client_config_t config = {};
    config.url = url;
    config.method = HTTP_METHOD_POST;
    config.event_handler = http_event_handler;
    config.user_data = &ctx;
    config.timeout_ms = HTTP_TIMEOUT_MS;

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        heap_caps_free(body);
        heap_caps_free(resp_buf);
        return -1;
    }

    char content_type[80];
    snprintf(content_type, sizeof(content_type),
             "multipart/form-data; boundary=%s", BOUNDARY);
    esp_http_client_set_header(client, "Content-Type", content_type);
    esp_http_client_set_post_field(client,
        reinterpret_cast<const char*>(body), body_len);

    ESP_LOGI(TAG, "Sending %d bytes to %s...", body_len, url);
    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);
    heap_caps_free(body);

    if (err != ESP_OK || status != 200 || ctx.len == 0) {
        ESP_LOGE(TAG, "Voice command request failed: %s (HTTP %d, %d bytes)",
                 esp_err_to_name(err), status, ctx.len);
        heap_caps_free(resp_buf);
        return -1;
    }

    resp_buf[ctx.len] = '\0';
    ESP_LOGI(TAG, "NAS response: %s", (char*)resp_buf);

    int result = 0;
    if (strstr(reinterpret_cast<char*>(resp_buf), "\"advance\"")) {
        result = 1;
    }

    heap_caps_free(resp_buf);
    return result;
}

int voice_command_execute(void) {
    if (!voice_command_is_configured()) {
        ESP_LOGW(TAG, "Voice command not configured");
        return -1;
    }

    uint8_t* wav_data = nullptr;
    int wav_len = 0;

    if (record_audio(&wav_data, &wav_len) != 0) {
        return -1;
    }

    int result = send_audio_to_nas(wav_data, wav_len);
    heap_caps_free(wav_data);

    if (result == 1) {
        ESP_LOGI(TAG, "Command 'advance' recognized, updating schedule");
        Application::GetInstance().AdvanceScheduleTask();
        tts_announce_async("好的，切换到下一个任务");
    } else if (result == 0) {
        ESP_LOGI(TAG, "No command recognized");
    }

    return result;
}

static void voice_command_task(void* param) {
    voice_command_execute();
    vTaskDelete(nullptr);
}

void voice_command_execute_async(void) {
    if (!voice_command_is_configured()) return;
    if (xTaskCreate(voice_command_task, "voice_cmd", 12288, nullptr, 4, nullptr) != pdPASS) {
        ESP_LOGE(TAG, "Failed to create voice command task");
    }
}
