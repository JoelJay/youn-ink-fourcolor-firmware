/**
 * @file schedule_sync_client.cc
 * @brief NAS schedule sync client — fetches manifest, illustrations, and task status.
 */

#include "schedule_sync_client.h"

#include <esp_http_client.h>
#include <esp_log.h>
#include <nvs_flash.h>

#include <cJSON.h>
#include <cstdio>
#include <cstring>

static const char* TAG = "sched_sync";

static const char* NVS_NAMESPACE = "epaper";
static const int HTTP_TIMEOUT_MS = 10000;
static const int HTTP_ILLUS_TIMEOUT_MS = 15000;
static const size_t HTTP_BUF_SIZE = 16384;

static char s_nas_url[128] = {0};
static char s_device_uid[32] = {0};
static char s_token[64] = {0};

static char s_http_buf[HTTP_BUF_SIZE];
static int s_http_len = 0;

static esp_err_t http_event_handler(esp_http_client_event_t* evt) {
    switch (evt->event_id) {
        case HTTP_EVENT_ON_DATA: {
            int space = (int)HTTP_BUF_SIZE - s_http_len - 1;
            if (space > 0) {
                int copy = (evt->data_len < space) ? evt->data_len : space;
                memcpy(s_http_buf + s_http_len, evt->data, copy);
                s_http_len += copy;
                s_http_buf[s_http_len] = '\0';
            }
            break;
        }
        default:
            break;
    }
    return ESP_OK;
}

int schedule_sync_init(void) {
    bool url_from_nvs = false;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs);

    if (err == ESP_OK) {
        size_t len = sizeof(s_nas_url);
        if (nvs_get_str(nvs, "nas_url", s_nas_url, &len) == ESP_OK && len >= 8) {
            url_from_nvs = true;
        }

        len = sizeof(s_device_uid);
        if (nvs_get_str(nvs, "device_uid", s_device_uid, &len) != ESP_OK) {
            s_device_uid[0] = '\0';
        }

        len = sizeof(s_token);
        if (nvs_get_str(nvs, "token", s_token, &len) != ESP_OK) {
            s_token[0] = '\0';
        }
        nvs_close(nvs);
    }

    if (!url_from_nvs) {
#ifdef CONFIG_SCHEDULE_DEFAULT_NAS_URL
        strncpy(s_nas_url, CONFIG_SCHEDULE_DEFAULT_NAS_URL, sizeof(s_nas_url) - 1);
        ESP_LOGI(TAG, "Using build-time default NAS URL: %s", s_nas_url);
#else
        ESP_LOGW(TAG, "NAS URL not configured");
        return -1;
#endif
    }

    ESP_LOGI(TAG, "Schedule sync init OK, NAS=%s", s_nas_url);
    return 0;
}

bool schedule_sync_is_configured(void) {
    return s_nas_url[0] != '\0';
}

static void set_auth_header(esp_http_client_handle_t client) {
    if (s_token[0]) {
        char auth[80];
        snprintf(auth, sizeof(auth), "Bearer %s", s_token);
        esp_http_client_set_header(client, "Authorization", auth);
    }
}

static int http_get_text(const char* url) {
    s_http_len = 0;
    s_http_buf[0] = '\0';

    esp_http_client_config_t config = {};
    config.url = url;
    config.event_handler = http_event_handler;
    config.timeout_ms = HTTP_TIMEOUT_MS;

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return -1;

    set_auth_header(client);

    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "HTTP GET failed: %s", esp_err_to_name(err));
        return -1;
    }
    return status;
}

static void parse_task(cJSON* item, schedule_task_t* t) {
    memset(t, 0, sizeof(*t));

    cJSON* j;
    j = cJSON_GetObjectItem(item, "id");
    if (j) t->id = j->valueint;

    j = cJSON_GetObjectItem(item, "name");
    if (j && j->valuestring) strncpy(t->name, j->valuestring, sizeof(t->name) - 1);

    j = cJSON_GetObjectItem(item, "duration");
    if (j && j->valuestring) strncpy(t->duration, j->valuestring, sizeof(t->duration) - 1);

    j = cJSON_GetObjectItem(item, "status");
    if (j && j->valuestring) strncpy(t->status, j->valuestring, sizeof(t->status) - 1);

    j = cJSON_GetObjectItem(item, "tags");
    if (j && cJSON_IsArray(j)) {
        t->tags[0] = '\0';
        int idx = 0;
        cJSON* tag;
        cJSON_ArrayForEach(tag, j) {
            if (tag->valuestring) {
                if (idx > 0 && idx < (int)sizeof(t->tags) - 1) {
                    t->tags[idx++] = ',';
                }
                int slen = strlen(tag->valuestring);
                int space = (int)sizeof(t->tags) - idx - 1;
                if (slen > space) slen = space;
                memcpy(t->tags + idx, tag->valuestring, slen);
                idx += slen;
            }
        }
        t->tags[idx] = '\0';
    }

    j = cJSON_GetObjectItem(item, "illustration");
    if (j && cJSON_IsObject(j)) {
        cJSON* id = cJSON_GetObjectItem(j, "id");
        if (id && id->valuestring) strncpy(t->illus_id, id->valuestring, sizeof(t->illus_id) - 1);
        cJSON* sha = cJSON_GetObjectItem(j, "sha256");
        if (sha && sha->valuestring) strncpy(t->illus_sha, sha->valuestring, sizeof(t->illus_sha) - 1);
    }

    j = cJSON_GetObjectItem(item, "illustrationLarge");
    if (j && cJSON_IsObject(j)) {
        cJSON* id = cJSON_GetObjectItem(j, "id");
        if (id && id->valuestring) strncpy(t->illus_lg_id, id->valuestring, sizeof(t->illus_lg_id) - 1);
        cJSON* sha = cJSON_GetObjectItem(j, "sha256");
        if (sha && sha->valuestring) strncpy(t->illus_lg_sha, sha->valuestring, sizeof(t->illus_lg_sha) - 1);
    }
}

int schedule_sync_fetch_manifest(schedule_manifest_t* out) {
    if (!out) return -1;
    memset(out, 0, sizeof(*out));

    char url[192];
    snprintf(url, sizeof(url), "%s/api/schedule/v1/manifest", s_nas_url);

    int status = http_get_text(url);
    if (status < 0) return -1;
    if (status == 204) return 1;
    if (status != 200) {
        ESP_LOGE(TAG, "Manifest HTTP %d", status);
        return -1;
    }

    cJSON* root = cJSON_Parse(s_http_buf);
    if (!root) {
        ESP_LOGE(TAG, "JSON parse failed");
        return -1;
    }

    cJSON* j;
    j = cJSON_GetObjectItem(root, "date");
    if (j && j->valuestring) strncpy(out->date, j->valuestring, sizeof(out->date) - 1);

    j = cJSON_GetObjectItem(root, "weekday");
    if (j && j->valuestring) strncpy(out->weekday, j->valuestring, sizeof(out->weekday) - 1);

    j = cJSON_GetObjectItem(root, "childName");
    if (j && j->valuestring) strncpy(out->child_name, j->valuestring, sizeof(out->child_name) - 1);

    j = cJSON_GetObjectItem(root, "currentTaskIndex");
    if (j) out->current_task_index = j->valueint;

    j = cJSON_GetObjectItem(root, "nextSyncSeconds");
    if (j) out->next_sync_seconds = j->valueint;

    j = cJSON_GetObjectItem(root, "tasks");
    if (j && cJSON_IsArray(j)) {
        cJSON* task_item;
        int i = 0;
        cJSON_ArrayForEach(task_item, j) {
            if (i >= SCHEDULE_MAX_TASKS) break;
            parse_task(task_item, &out->tasks[i]);
            i++;
        }
        out->task_count = i;
    }

    cJSON_Delete(root);

    if (out->current_task_index >= out->task_count) {
        out->current_task_index = out->task_count;
    }

    ESP_LOGI(TAG, "Manifest: %s %s, %d tasks, current=%d",
             out->date, out->weekday, out->task_count, out->current_task_index);
    return 0;
}

typedef struct {
    uint8_t* buf;
    int len;
    int cap;
} bin_download_ctx_t;

static esp_err_t http_bin_handler(esp_http_client_event_t* evt) {
    if (evt->event_id == HTTP_EVENT_ON_DATA && evt->user_data) {
        bin_download_ctx_t* ctx = (bin_download_ctx_t*)evt->user_data;
        int space = ctx->cap - ctx->len;
        if (space > 0) {
            int copy = (evt->data_len < space) ? evt->data_len : space;
            memcpy(ctx->buf + ctx->len, evt->data, copy);
            ctx->len += copy;
        }
    }
    return ESP_OK;
}

int schedule_sync_fetch_illustration(const char* illus_id, int width, int height,
                                     uint8_t* buf, int buf_size) {
    if (!illus_id || !buf || buf_size <= 0) return -1;

    char url[256];
    snprintf(url, sizeof(url), "%s/api/schedule/v1/illustration/%s?width=%d&height=%d",
             s_nas_url, illus_id, width, height);

    bin_download_ctx_t ctx = {buf, 0, buf_size};

    esp_http_client_config_t config = {};
    config.url = url;
    config.event_handler = http_bin_handler;
    config.user_data = &ctx;
    config.timeout_ms = HTTP_ILLUS_TIMEOUT_MS;

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return -1;

    set_auth_header(client);

    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (err != ESP_OK || status != 200) {
        ESP_LOGE(TAG, "Illustration download failed: %s (HTTP %d)", esp_err_to_name(err), status);
        return -1;
    }

    ESP_LOGI(TAG, "Illustration '%s' %dx%d: %d bytes", illus_id, width, height, ctx.len);
    return 0;
}

int schedule_sync_mark_done(int task_id) {
    char url[192];
    snprintf(url, sizeof(url), "%s/api/schedule/v1/task/%d/done", s_nas_url, task_id);

    s_http_len = 0;
    s_http_buf[0] = '\0';

    esp_http_client_config_t config = {};
    config.url = url;
    config.method = HTTP_METHOD_POST;
    config.event_handler = http_event_handler;
    config.timeout_ms = HTTP_TIMEOUT_MS;

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return -1;

    set_auth_header(client);
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_post_field(client, "{}", 2);

    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (err != ESP_OK || status != 200) {
        ESP_LOGE(TAG, "Mark done failed: %s (HTTP %d)", esp_err_to_name(err), status);
        return -1;
    }

    ESP_LOGI(TAG, "Task %d marked done", task_id);
    return 0;
}

int schedule_sync_advance(void) {
    char url[192];
    snprintf(url, sizeof(url), "%s/api/schedule/v1/advance", s_nas_url);

    s_http_len = 0;
    s_http_buf[0] = '\0';

    esp_http_client_config_t config = {};
    config.url = url;
    config.method = HTTP_METHOD_POST;
    config.event_handler = http_event_handler;
    config.timeout_ms = HTTP_TIMEOUT_MS;

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return -1;

    set_auth_header(client);
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_post_field(client, "{}", 2);

    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (err != ESP_OK || status != 200) {
        ESP_LOGE(TAG, "Advance failed: %s (HTTP %d)", esp_err_to_name(err), status);
        return -1;
    }

    ESP_LOGI(TAG, "Schedule advanced to next task");
    return 0;
}
