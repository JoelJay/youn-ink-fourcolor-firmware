/**
 * @file tts_announcer.cc
 * @brief NAS-based TTS announcer implementation.
 *
 * Flow: HTTP POST JSON → NAS synthesizes → returns Ogg/Opus → PlaySound()
 */

#include "tts_announcer.h"

#include <cstdio>
#include <cstring>
#include <string_view>

#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <nvs_flash.h>

#include "application.h"

static const char* TAG = "tts_ann";
static const char* NVS_NAMESPACE = "epaper";
static const int HTTP_TIMEOUT_MS = 15000;
static const size_t TTS_MAX_AUDIO_SIZE = 128 * 1024;

static char s_nas_url[128] = {0};

typedef struct {
    uint8_t* buf;
    int len;
    int cap;
} tts_dl_ctx_t;

static esp_err_t tts_http_handler(esp_http_client_event_t* evt) {
    if (evt->event_id == HTTP_EVENT_ON_DATA && evt->user_data) {
        tts_dl_ctx_t* ctx = static_cast<tts_dl_ctx_t*>(evt->user_data);
        int space = ctx->cap - ctx->len;
        if (space > 0) {
            int copy = (evt->data_len < space) ? evt->data_len : space;
            memcpy(ctx->buf + ctx->len, evt->data, copy);
            ctx->len += copy;
        }
    }
    return ESP_OK;
}

int tts_announcer_init(void) {
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs);
    if (err == ESP_OK) {
        size_t len = sizeof(s_nas_url);
        if (nvs_get_str(nvs, "nas_url", s_nas_url, &len) == ESP_OK && len >= 8) {
            nvs_close(nvs);
            ESP_LOGI(TAG, "TTS ready, NAS=%s", s_nas_url);
            return 0;
        }
        nvs_close(nvs);
    }

#ifdef CONFIG_SCHEDULE_DEFAULT_NAS_URL
    strncpy(s_nas_url, CONFIG_SCHEDULE_DEFAULT_NAS_URL, sizeof(s_nas_url) - 1);
    ESP_LOGI(TAG, "TTS using build-time NAS: %s", s_nas_url);
    return 0;
#else
    ESP_LOGW(TAG, "NAS URL not configured for TTS");
    return -1;
#endif
}

bool tts_announcer_is_configured(void) {
    return s_nas_url[0] != '\0';
}

int tts_announce(const char* text) {
    if (!text || text[0] == '\0') return -1;
    if (!tts_announcer_is_configured()) {
        ESP_LOGW(TAG, "TTS not configured");
        return -1;
    }

    char url[256];
    snprintf(url, sizeof(url), "%s/api/tts/v1/synthesize", s_nas_url);

    // JSON body — task names are plain UTF-8 without special chars
    char json_body[640];
    snprintf(json_body, sizeof(json_body), "{\"text\":\"%s\"}", text);

    uint8_t* audio_buf = static_cast<uint8_t*>(
        heap_caps_malloc(TTS_MAX_AUDIO_SIZE, MALLOC_CAP_SPIRAM));
    if (!audio_buf) {
        ESP_LOGE(TAG, "PSRAM alloc failed (%d bytes)", (int)TTS_MAX_AUDIO_SIZE);
        return -1;
    }

    tts_dl_ctx_t ctx = {audio_buf, 0, static_cast<int>(TTS_MAX_AUDIO_SIZE)};

    esp_http_client_config_t config = {};
    config.url = url;
    config.method = HTTP_METHOD_POST;
    config.event_handler = tts_http_handler;
    config.user_data = &ctx;
    config.timeout_ms = HTTP_TIMEOUT_MS;

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        heap_caps_free(audio_buf);
        return -1;
    }

    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_post_field(client, json_body, strlen(json_body));

    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (err != ESP_OK || status != 200 || ctx.len == 0) {
        ESP_LOGE(TAG, "TTS request failed: %s (HTTP %d, %d bytes)",
                 esp_err_to_name(err), status, ctx.len);
        heap_caps_free(audio_buf);
        return -1;
    }

    ESP_LOGI(TAG, "TTS audio received: %d bytes, playing...", ctx.len);

    std::string_view ogg_data(reinterpret_cast<const char*>(audio_buf), ctx.len);
    Application::GetInstance().PlaySound(ogg_data);

    heap_caps_free(audio_buf);
    return 0;
}

static void tts_task_fn(void* param) {
    char* text = static_cast<char*>(param);
    tts_announce(text);
    free(text);
    vTaskDelete(nullptr);
}

void tts_announce_async(const char* text) {
    if (!text || text[0] == '\0') return;
    if (!tts_announcer_is_configured()) return;

    char* copy = strdup(text);
    if (!copy) return;

    if (xTaskCreate(tts_task_fn, "tts_ann", 8192, copy, 3, nullptr) != pdPASS) {
        ESP_LOGE(TAG, "Failed to create TTS task");
        free(copy);
    }
}
