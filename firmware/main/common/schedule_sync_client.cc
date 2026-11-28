/**
 * @file schedule_sync_client.cc
 * @brief NAS schedule sync client — fetches manifest, illustrations, and task status.
 */

#include "schedule_sync_client.h"

#include <esp_http_client.h>
#include <esp_log.h>
#include <nvs_flash.h>

#include <cJSON.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <strings.h>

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
static time_t s_http_date = 0;

static time_t utc_tm_to_time_t(const struct tm& utc) {
    int y = utc.tm_year + 1900;
    unsigned m = static_cast<unsigned>(utc.tm_mon + 1);
    unsigned d = static_cast<unsigned>(utc.tm_mday);
    y -= (m <= 2);
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    const int64_t days = static_cast<int64_t>(era) * 146097 + static_cast<int64_t>(doe) - 719468;
    return static_cast<time_t>(days * 86400 + utc.tm_hour * 3600 + utc.tm_min * 60 + utc.tm_sec);
}

static esp_err_t http_event_handler(esp_http_client_event_t* evt) {
    switch (evt->event_id) {
        case HTTP_EVENT_ON_HEADER: {
            if (evt->header_key && evt->header_value && strcasecmp(evt->header_key, "Date") == 0) {
                struct tm utc = {};
                if (strptime(evt->header_value, "%a, %d %b %Y %H:%M:%S GMT", &utc)) {
                    s_http_date = utc_tm_to_time_t(utc);
                }
            }
            break;
        }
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
    s_http_date = 0;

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

static int parse_start_minutes(const char* start) {
    int hours = 0;
    int minutes = 0;
    char extra;
    if (!start || sscanf(start, "%2d:%2d%c", &hours, &minutes, &extra) != 2 ||
        hours < 0 || hours > 23 || minutes < 0 || minutes > 59) {
        return 24 * 60;
    }
    return hours * 60 + minutes;
}

static void copy_utf8_label(char* dest, size_t size, const char* source) {
    size_t bytes = std::min(strlen(source), size - 1);
    while (bytes > 0 && (static_cast<unsigned char>(source[bytes]) & 0xc0) == 0x80) {
        --bytes;
    }
    memcpy(dest, source, bytes);
    dest[bytes] = '\0';
}

static void align_refresh_to_task_boundary(schedule_manifest_t* manifest, const struct tm& local) {
    char date[16];
    if (!strftime(date, sizeof(date), "%Y-%m-%d", &local) ||
        strcmp(manifest->date, date) != 0 || manifest->next_sync_seconds <= 0) {
        return;
    }
    const int now_seconds = local.tm_hour * 3600 + local.tm_min * 60 + local.tm_sec;
    int next_seconds = std::min(manifest->next_sync_seconds, 24 * 3600 - now_seconds);
    for (int i = 0; i < manifest->task_count; ++i) {
        const char* range = manifest->tasks[i].duration;
        if (strlen(range) != 11 || range[5] != '-') continue;
        char start[6] = {};
        memcpy(start, range, sizeof(start) - 1);
        for (const char* part : {static_cast<const char*>(start), range + 6}) {
            const int boundary = parse_start_minutes(part) * 60;
            if (boundary > now_seconds && boundary < 24 * 3600) {
                next_seconds = std::min(next_seconds, boundary - now_seconds);
            }
        }
    }
    manifest->next_sync_seconds = next_seconds;
}

// Calendar v2 expands fixed routines and enabled rules for days without a plan.
static int fetch_calendar_routines(schedule_manifest_t* out) {
    // The NAS supplies its UTC time even on a 204. Use it before SNTP is ready.
    const time_t now = s_http_date > 0 ? s_http_date : time(nullptr);
    struct tm local = {};
    if (!localtime_r(&now, &local) || local.tm_year < 124) {
        out->next_sync_seconds = 15;
        return 1;
    }
    char date[16];
    strftime(date, sizeof(date), "%Y-%m-%d", &local);
    char url[224];
    snprintf(url, sizeof(url), "%s/api/v2/schedule/week?start=%s&end=%s",
             s_nas_url, date, date);
    const int status = http_get_text(url);
    if (status == 404 || status == 204) return 1;
    if (status != 200) {
        ESP_LOGW(TAG, "Calendar fallback HTTP %d", status);
        return -1;
    }

    cJSON* root = cJSON_Parse(s_http_buf);
    const cJSON* tasks = cJSON_GetObjectItem(cJSON_GetObjectItem(root, "tasks"), date);
    if (!cJSON_IsArray(tasks)) {
        cJSON_Delete(root);
        return -1;
    }

    struct Entry {
        const cJSON* task;
        int start;
    };
    std::array<Entry, SCHEDULE_MAX_TASKS> entries;
    int count = 0;
    cJSON* item;
    cJSON_ArrayForEach(item, tasks) {
        const cJSON* id = cJSON_GetObjectItem(item, "id");
        if (!cJSON_IsNumber(id) || id->valueint >= 0) continue;
        const char* start = cJSON_GetStringValue(cJSON_GetObjectItem(item, "start_time"));
        entries[count++] = {item, parse_start_minutes(start)};
        if (count == SCHEDULE_MAX_TASKS) break;
    }
    if (count == 0) {
        cJSON_Delete(root);
        return 1;
    }
    std::stable_sort(entries.begin(), entries.begin() + count,
                     [](const Entry& a, const Entry& b) { return a.start < b.start; });

    const int now_minutes = local.tm_hour * 60 + local.tm_min;
    out->current_task_index = count - 1;
    out->read_only = true;
    out->task_count = count;
    out->next_sync_seconds = 300;
    copy_utf8_label(out->date, sizeof(out->date), date);
    bool selected = false;
    for (int i = 0; i < count; ++i) {
        const auto [task, start] = entries[i];
        auto& target = out->tasks[i];
        target.id = cJSON_GetObjectItem(task, "id")->valueint;
        const char* label = cJSON_GetStringValue(cJSON_GetObjectItem(task, "short_title"));
        if (!label || !*label) label = cJSON_GetStringValue(cJSON_GetObjectItem(task, "title"));
        copy_utf8_label(target.name, sizeof(target.name), label && *label ? label : "日程");
        const cJSON* minutes = cJSON_GetObjectItem(task, "duration_minutes");
        const int duration = cJSON_IsNumber(minutes) ? std::clamp(minutes->valueint, 0, 24 * 60) : 0;
        if (start >= 0 && start < 24 * 60) {
            const int end = start + duration;
            const unsigned start_h = static_cast<unsigned>(start / 60) % 24u;
            const unsigned start_m = static_cast<unsigned>(start % 60) % 60u;
            const unsigned end_h = static_cast<unsigned>(end / 60) % 24u;
            const unsigned end_m = static_cast<unsigned>(end % 60) % 60u;
            snprintf(target.duration, sizeof(target.duration), "%02u:%02u-%02u:%02u",
                     start_h, start_m, end_h, end_m);
            if (!selected && (start > now_minutes || end > now_minutes)) {
                out->current_task_index = i;
                selected = true;
            }
        }
        const char* illustration = cJSON_GetStringValue(cJSON_GetObjectItem(task, "illustration"));
        if (illustration && *illustration && strlen(illustration) + 3 < sizeof(target.illus_id) &&
            strspn(illustration, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")
                == strlen(illustration)) {
            snprintf(target.illus_id, sizeof(target.illus_id), "%s_v2", illustration);
            snprintf(target.illus_lg_id, sizeof(target.illus_lg_id), "%s_v2", illustration);
        }
    }
    cJSON_Delete(root);
    align_refresh_to_task_boundary(out, local);
    ESP_LOGI(TAG, "Calendar fallback: %s, %d read-only tasks", out->date, count);
    return 0;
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
    if (status == 204) return fetch_calendar_routines(out);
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

    j = cJSON_GetObjectItem(root, "readOnly");
    if (cJSON_IsBool(j)) out->read_only = cJSON_IsTrue(j);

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
        out->current_task_index = (out->read_only && out->task_count > 0)
            ? (out->task_count - 1)
            : out->task_count;
    }

    const time_t now = s_http_date > 0 ? s_http_date : time(nullptr);
    struct tm local = {};
    if (localtime_r(&now, &local)) align_refresh_to_task_boundary(out, local);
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

    esp_http_client_config_t config = {};
    config.url = url;
    config.method = HTTP_METHOD_POST;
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

    esp_http_client_config_t config = {};
    config.url = url;
    config.method = HTTP_METHOD_POST;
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
