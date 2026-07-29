/**
 * @file epaper_sync_client.cc
 * @brief NAS e-paper sync client implementation.
 */

#include "epaper_sync_client.h"
#include "photo_storage.h"
#include "board.h"

#include <esp_http_client.h>
#include <esp_log.h>
#include <esp_mac.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <mbedtls/md.h>
#include <nvs_flash.h>

#include <cJSON.h>
#include <cstdio>
#include <cstring>

static const char* TAG = "EpaperSync";

static const char* NVS_NAMESPACE = "epaper";
static const int DEFAULT_SYNC_SECONDS = 300;
static const int HTTP_TIMEOUT_MS = 15000;
static const int MAX_RETRIES = 2;
static const size_t MANIFEST_BUF_SIZE = 1024;

static epaper_frame_ready_cb_t s_frame_cb = nullptr;
static epaper_sync_done_cb_t s_done_cb = nullptr;

static struct {
    char nas_url[128];
    char device_uid[32];
    char token[128];
    int sync_interval_seconds;
    int last_content_version;
    char last_sha256[65];
    bool initialized;

    epaper_sync_state_t state;
    bool task_running;
    char error_msg[64];
    int next_sync_seconds;

    uint8_t* frame_buffer;
    size_t frame_received;
} s_ctx;

static void set_state(epaper_sync_state_t state) {
    s_ctx.state = state;
    ESP_LOGI(TAG, "State -> %d", state);
}

static void set_error(const char* msg) {
    snprintf(s_ctx.error_msg, sizeof(s_ctx.error_msg), "%s", msg);
    set_state(EPAPER_SYNC_ERROR);
    ESP_LOGE(TAG, "Sync error: %s", msg);
}

static void read_nvs_config(void) {
    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
        ESP_LOGW(TAG, "NVS namespace '%s' not found, using defaults", NVS_NAMESPACE);
        return;
    }

    size_t len;

    len = sizeof(s_ctx.nas_url);
    if (nvs_get_str(handle, "nas_url", s_ctx.nas_url, &len) != ESP_OK) {
        s_ctx.nas_url[0] = '\0';
    }

    len = sizeof(s_ctx.device_uid);
    if (nvs_get_str(handle, "device_uid", s_ctx.device_uid, &len) != ESP_OK) {
        uint8_t mac[6];
        esp_read_mac(mac, ESP_MAC_WIFI_STA);
        snprintf(s_ctx.device_uid, sizeof(s_ctx.device_uid),
                 "%02X:%02X:%02X:%02X:%02X:%02X",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    }

    len = sizeof(s_ctx.token);
    if (nvs_get_str(handle, "token", s_ctx.token, &len) != ESP_OK) {
        s_ctx.token[0] = '\0';
    }

    int32_t val;
    if (nvs_get_i32(handle, "sync_sec", &val) == ESP_OK) {
        s_ctx.sync_interval_seconds = (int)val;
    }
    if (nvs_get_i32(handle, "last_ver", &val) == ESP_OK) {
        s_ctx.last_content_version = (int)val;
    }

    len = sizeof(s_ctx.last_sha256);
    if (nvs_get_str(handle, "last_sha", s_ctx.last_sha256, &len) != ESP_OK) {
        s_ctx.last_sha256[0] = '\0';
    }

    nvs_close(handle);
}

static void save_nvs_last_version(int version, const char* sha256, int sync_seconds) {
    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to open NVS for write");
        return;
    }
    nvs_set_i32(handle, "last_ver", version);
    nvs_set_str(handle, "last_sha", sha256);
    if (sync_seconds > 0) {
        nvs_set_i32(handle, "sync_sec", sync_seconds);
    }
    nvs_commit(handle);
    nvs_close(handle);
}

/* --- HTTP helpers --- */

typedef struct {
    char* buf;
    size_t capacity;
    size_t len;
} http_response_t;

static esp_err_t http_event_handler(esp_http_client_event_t* evt) {
    http_response_t* resp = (http_response_t*)evt->user_data;
    if (!resp) return ESP_OK;

    switch (evt->event_id) {
        case HTTP_EVENT_ON_DATA:
            if (resp->len + evt->data_len < resp->capacity) {
                memcpy(resp->buf + resp->len, evt->data, evt->data_len);
                resp->len += evt->data_len;
            }
            break;
        default:
            break;
    }
    return ESP_OK;
}

static esp_err_t bin_download_handler(esp_http_client_event_t* evt) {
    switch (evt->event_id) {
        case HTTP_EVENT_ON_DATA:
            if (s_ctx.frame_received + evt->data_len <= EPAPER_FRAME_SIZE) {
                memcpy(s_ctx.frame_buffer + s_ctx.frame_received, evt->data, evt->data_len);
                s_ctx.frame_received += evt->data_len;
            } else {
                ESP_LOGE(TAG, "Frame buffer overflow: received=%zu + new=%d > %d",
                         s_ctx.frame_received, evt->data_len, EPAPER_FRAME_SIZE);
            }
            break;
        default:
            break;
    }
    return ESP_OK;
}

/* --- Manifest fetch --- */

static bool fetch_manifest(epaper_manifest_t* manifest) {
    char url[256];
    snprintf(url, sizeof(url), "%s/api/epaper/v1/devices/%s/manifest",
             s_ctx.nas_url, s_ctx.device_uid);

    char auth_header[160];
    snprintf(auth_header, sizeof(auth_header), "Bearer %s", s_ctx.token);

    char resp_buf[MANIFEST_BUF_SIZE];
    http_response_t resp = {resp_buf, sizeof(resp_buf), 0};

    esp_http_client_config_t config = {};
    config.url = url;
    config.timeout_ms = HTTP_TIMEOUT_MS;
    config.event_handler = http_event_handler;
    config.user_data = &resp;
    config.disable_auto_redirect = false;

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        set_error("HTTP init failed");
        return false;
    }

    esp_http_client_set_header(client, "Authorization", auth_header);

    esp_err_t err = esp_http_client_perform(client);
    int status_code = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (err != ESP_OK) {
        set_error("Manifest request failed");
        return false;
    }

    if (status_code == 204) {
        ESP_LOGI(TAG, "No active frame (204)");
        set_state(EPAPER_SYNC_NO_CHANGE);
        return false;
    }

    if (status_code != 200) {
        char msg[48];
        snprintf(msg, sizeof(msg), "Manifest HTTP %d", status_code);
        set_error(msg);
        return false;
    }

    resp_buf[resp.len < MANIFEST_BUF_SIZE ? resp.len : MANIFEST_BUF_SIZE - 1] = '\0';

    cJSON* root = cJSON_Parse(resp_buf);
    if (!root) {
        set_error("Manifest JSON parse error");
        return false;
    }

    manifest->frame_id = cJSON_GetObjectItem(root, "frameId")
                             ? cJSON_GetObjectItem(root, "frameId")->valueint : 0;
    manifest->content_version = cJSON_GetObjectItem(root, "contentVersion")
                                    ? cJSON_GetObjectItem(root, "contentVersion")->valueint : 0;
    manifest->file_size = cJSON_GetObjectItem(root, "fileSize")
                              ? cJSON_GetObjectItem(root, "fileSize")->valueint : 0;
    manifest->next_sync_seconds = cJSON_GetObjectItem(root, "nextSyncSeconds")
                                      ? cJSON_GetObjectItem(root, "nextSyncSeconds")->valueint
                                      : DEFAULT_SYNC_SECONDS;

    cJSON* sha_item = cJSON_GetObjectItem(root, "sha256");
    if (sha_item && sha_item->valuestring) {
        snprintf(manifest->sha256, sizeof(manifest->sha256), "%s", sha_item->valuestring);
    }

    cJSON* url_item = cJSON_GetObjectItem(root, "imageUrl");
    if (url_item && url_item->valuestring) {
        snprintf(manifest->image_url, sizeof(manifest->image_url), "%s", url_item->valuestring);
    }

    cJSON_Delete(root);

    ESP_LOGI(TAG, "Manifest: frame=%d ver=%d size=%d sha=%.12s...",
             manifest->frame_id, manifest->content_version,
             manifest->file_size, manifest->sha256);

    return true;
}

/* --- Frame download --- */

static bool download_frame(const epaper_manifest_t* manifest) {
    char url[256];
    if (manifest->image_url[0] == '/') {
        snprintf(url, sizeof(url), "%s%s", s_ctx.nas_url, manifest->image_url);
    } else {
        snprintf(url, sizeof(url), "%s", manifest->image_url);
    }

    char auth_header[160];
    snprintf(auth_header, sizeof(auth_header), "Bearer %s", s_ctx.token);

    s_ctx.frame_received = 0;

    esp_http_client_config_t config = {};
    config.url = url;
    config.timeout_ms = HTTP_TIMEOUT_MS;
    config.event_handler = bin_download_handler;
    config.disable_auto_redirect = false;

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        set_error("Download HTTP init failed");
        return false;
    }

    esp_http_client_set_header(client, "Authorization", auth_header);

    esp_err_t err = esp_http_client_perform(client);
    int status_code = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (err != ESP_OK || status_code != 200) {
        char msg[48];
        snprintf(msg, sizeof(msg), "Download failed: HTTP %d", status_code);
        set_error(msg);
        return false;
    }

    if ((int)s_ctx.frame_received != manifest->file_size) {
        char msg[64];
        snprintf(msg, sizeof(msg), "Size mismatch: %zu vs %d",
                 s_ctx.frame_received, manifest->file_size);
        set_error(msg);
        return false;
    }

    ESP_LOGI(TAG, "Downloaded %zu bytes", s_ctx.frame_received);
    return true;
}

/* --- SHA-256 verify --- */

static bool verify_sha256(const uint8_t* data, size_t len, const char* expected_hex) {
    uint8_t hash[32];
    const mbedtls_md_info_t* md_info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (!md_info || mbedtls_md(md_info, data, len, hash) != 0) {
        ESP_LOGE(TAG, "SHA-256 computation failed");
        return false;
    }

    char hex[65];
    for (int i = 0; i < 32; i++) {
        snprintf(hex + i * 2, 3, "%02x", hash[i]);
    }

    bool ok = (strncmp(hex, expected_hex, 64) == 0);
    if (!ok) {
        ESP_LOGE(TAG, "SHA-256 mismatch: got %.16s... expected %.16s...", hex, expected_hex);
    }
    return ok;
}

/* --- ACK --- */

static int get_battery_percent(void) {
    int level = -1;
    bool charging = false, discharging = false;
    Board::GetInstance().GetBatteryLevel(level, charging, discharging);
    return level >= 0 ? level : 0;
}

static void send_ack(const epaper_manifest_t* manifest, const char* status) {
    char url[256];
    snprintf(url, sizeof(url), "%s/api/epaper/v1/devices/%s/ack",
             s_ctx.nas_url, s_ctx.device_uid);

    char auth_header[160];
    snprintf(auth_header, sizeof(auth_header), "Bearer %s", s_ctx.token);

    int battery = get_battery_percent();
    char body[256];
    snprintf(body, sizeof(body),
             "{\"frameId\":%d,\"status\":\"%s\",\"firmwareVersion\":\"%s\",\"batteryPercent\":%d}",
             manifest->frame_id, status, PROJECT_VER, battery);

    esp_http_client_config_t config = {};
    config.url = url;
    config.timeout_ms = HTTP_TIMEOUT_MS;
    config.method = HTTP_METHOD_POST;

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        ESP_LOGW(TAG, "ACK HTTP init failed");
        return;
    }

    esp_http_client_set_header(client, "Authorization", auth_header);
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_post_field(client, body, strlen(body));

    esp_err_t err = esp_http_client_perform(client);
    int status_code = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (err == ESP_OK && status_code == 200) {
        ESP_LOGI(TAG, "ACK sent: frame=%d status=%s", manifest->frame_id, status);
    } else {
        ESP_LOGW(TAG, "ACK failed: err=%d HTTP=%d", err, status_code);
    }
}

/* --- Main sync task --- */

static void sync_task(void* arg) {
    set_state(EPAPER_SYNC_FETCHING_MANIFEST);

    epaper_manifest_t manifest = {};

    if (!fetch_manifest(&manifest)) {
        if (s_ctx.state == EPAPER_SYNC_NO_CHANGE) {
            ESP_LOGI(TAG, "No frame available, sleeping");
        }
        goto done;
    }

    s_ctx.next_sync_seconds = manifest.next_sync_seconds;

    if (manifest.content_version == s_ctx.last_content_version &&
        s_ctx.last_sha256[0] != '\0' &&
        strncmp(manifest.sha256, s_ctx.last_sha256, 64) == 0) {
        ESP_LOGI(TAG, "Content unchanged (ver=%d), skipping refresh", manifest.content_version);
        set_state(EPAPER_SYNC_NO_CHANGE);
        send_ack(&manifest, "no_change");
        goto done;
    }

    if (manifest.file_size != EPAPER_FRAME_SIZE) {
        char msg[48];
        snprintf(msg, sizeof(msg), "Unexpected frame size: %d", manifest.file_size);
        set_error(msg);
        send_ack(&manifest, "error");
        goto done;
    }

    s_ctx.frame_buffer = (uint8_t*)heap_caps_malloc(EPAPER_FRAME_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_ctx.frame_buffer) {
        s_ctx.frame_buffer = (uint8_t*)malloc(EPAPER_FRAME_SIZE);
    }
    if (!s_ctx.frame_buffer) {
        set_error("Out of memory for frame");
        send_ack(&manifest, "error");
        goto done;
    }

    set_state(EPAPER_SYNC_DOWNLOADING);
    for (int attempt = 1; attempt <= MAX_RETRIES; attempt++) {
        if (download_frame(&manifest)) break;
        if (attempt < MAX_RETRIES) {
            ESP_LOGW(TAG, "Download retry %d/%d", attempt, MAX_RETRIES);
            vTaskDelay(pdMS_TO_TICKS(1000));
            s_ctx.frame_received = 0;
        }
    }
    if (s_ctx.state == EPAPER_SYNC_ERROR) {
        send_ack(&manifest, "error");
        goto cleanup;
    }

    set_state(EPAPER_SYNC_VERIFYING);
    if (!verify_sha256(s_ctx.frame_buffer, s_ctx.frame_received, manifest.sha256)) {
        set_error("SHA-256 verification failed");
        send_ack(&manifest, "error");
        goto cleanup;
    }

    set_state(EPAPER_SYNC_SAVING);
    {
        PhotoInfo info = {};
        snprintf(info.id, sizeof(info.id), "nas%d", manifest.frame_id);
        snprintf(info.title, sizeof(info.title), "NAS日程");
        snprintf(info.date, sizeof(info.date), "%s", "");
        snprintf(info.location, sizeof(info.location), "NAS");
        snprintf(info.body, sizeof(info.body), "NAS自动同步 v%d", manifest.content_version);
        info.width = EPAPER_FRAME_WIDTH;
        info.height = EPAPER_FRAME_HEIGHT;
        info.file_size = EPAPER_FRAME_SIZE;

        int save_result = photo_save(&info, s_ctx.frame_buffer);
        if (save_result != 0) {
            ESP_LOGW(TAG, "SPIFFS save failed (non-fatal), frame still in buffer");
        } else if (s_frame_cb) {
            s_frame_cb(info.id);
        }
    }

    send_ack(&manifest, "downloaded");

    set_state(EPAPER_SYNC_REFRESHING_DISPLAY);
    ESP_LOGI(TAG, "Display refresh requested, waiting for e-paper...");
    vTaskDelay(pdMS_TO_TICKS(15000));

    set_state(EPAPER_SYNC_ACKING);
    send_ack(&manifest, "displayed");

    save_nvs_last_version(manifest.content_version, manifest.sha256,
                          manifest.next_sync_seconds);
    s_ctx.last_content_version = manifest.content_version;
    snprintf(s_ctx.last_sha256, sizeof(s_ctx.last_sha256), "%s", manifest.sha256);

    ESP_LOGI(TAG, "Sync complete: frame=%d ver=%d", manifest.frame_id, manifest.content_version);

cleanup:
    if (s_ctx.frame_buffer) {
        free(s_ctx.frame_buffer);
        s_ctx.frame_buffer = nullptr;
    }

done:
    if (s_ctx.state != EPAPER_SYNC_ERROR && s_ctx.state != EPAPER_SYNC_NO_CHANGE) {
        set_state(EPAPER_SYNC_IDLE);
    }
    if (s_done_cb) {
        int interval = s_ctx.next_sync_seconds > 0 ? s_ctx.next_sync_seconds
                                                    : (s_ctx.sync_interval_seconds > 0 ? s_ctx.sync_interval_seconds
                                                                                       : DEFAULT_SYNC_SECONDS);
        s_done_cb(interval);
    }
    s_ctx.task_running = false;
    vTaskDelete(nullptr);
}

/* --- Public API --- */

int epaper_sync_init(void) {
    memset(&s_ctx, 0, sizeof(s_ctx));
    s_ctx.sync_interval_seconds = DEFAULT_SYNC_SECONDS;
    s_ctx.next_sync_seconds = DEFAULT_SYNC_SECONDS;

    read_nvs_config();

    if (s_ctx.nas_url[0] == '\0') {
        ESP_LOGW(TAG, "NAS URL not configured — sync disabled");
        s_ctx.initialized = false;
        return -1;
    }

    ESP_LOGI(TAG, "Sync client initialized: nas=%s uid=%s interval=%ds",
             s_ctx.nas_url, s_ctx.device_uid, s_ctx.sync_interval_seconds);
    s_ctx.initialized = true;
    return 0;
}

void epaper_sync_start(void) {
    if (!s_ctx.initialized) {
        ESP_LOGW(TAG, "Sync not initialized, skipping");
        return;
    }
    if (s_ctx.task_running) {
        ESP_LOGW(TAG, "Sync already running, skipping");
        return;
    }

    s_ctx.task_running = true;
    s_ctx.error_msg[0] = '\0';

    BaseType_t ret = xTaskCreate(sync_task, "epaper_sync", 8192, nullptr, 5, nullptr);
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create sync task");
        s_ctx.task_running = false;
    }
}

epaper_sync_state_t epaper_sync_get_state(void) {
    return s_ctx.state;
}

bool epaper_sync_is_running(void) {
    return s_ctx.task_running;
}

const char* epaper_sync_get_error(void) {
    return s_ctx.error_msg;
}

int epaper_sync_get_interval_seconds(void) {
    if (s_ctx.next_sync_seconds > 0) return s_ctx.next_sync_seconds;
    return s_ctx.sync_interval_seconds > 0 ? s_ctx.sync_interval_seconds : DEFAULT_SYNC_SECONDS;
}

bool epaper_sync_is_configured(void) {
    return s_ctx.initialized && s_ctx.nas_url[0] != '\0';
}

void epaper_sync_set_frame_callback(epaper_frame_ready_cb_t cb) {
    s_frame_cb = cb;
}

void epaper_sync_set_done_callback(epaper_sync_done_cb_t cb) {
    s_done_cb = cb;
}
