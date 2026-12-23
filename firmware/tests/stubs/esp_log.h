#ifndef HOST_TEST_ESP_LOG_H
#define HOST_TEST_ESP_LOG_H

extern int g_host_esp_logw_count;

#define ESP_LOGI(tag, fmt, ...) ((void)(tag))
#define ESP_LOGW(tag, fmt, ...) do { (void)(tag); ++g_host_esp_logw_count; } while (0)
#define ESP_LOGE(tag, fmt, ...) ((void)(tag))

#endif  // HOST_TEST_ESP_LOG_H
