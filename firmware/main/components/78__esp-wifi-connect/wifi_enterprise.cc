#include "wifi_enterprise.h"

#include <esp_eap_client.h>
#include <esp_err.h>
#include <esp_log.h>

#define TAG "WifiEnterprise"

namespace {

bool CheckEapResult(esp_err_t err, const char* operation) {
    if (err == ESP_OK) {
        return true;
    }
    ESP_LOGE(TAG, "%s failed: %s", operation, esp_err_to_name(err));
    return false;
}

bool ResetEapConfiguration() {
    esp_err_t err = esp_wifi_sta_enterprise_disable();
    if (err == ESP_OK || err == ESP_ERR_INVALID_STATE) {
        return true;
    }
    ESP_LOGE(TAG, "Failed to reset enterprise authentication: %s", esp_err_to_name(err));
    return false;
}

}  // namespace

bool ConfigureWifiAuthentication(const SsidItem& item) {
    if (!ResetEapConfiguration()) {
        return false;
    }
    if (!item.IsEnterprise()) {
        return true;
    }

    if (item.identity.empty() || item.identity.size() >= 128 ||
        item.password.empty() || item.password.size() >= 128 ||
        item.anonymous_identity.size() >= 128) {
        ESP_LOGE(TAG, "Invalid PEAP/MSCHAPV2 credentials for SSID %s", item.ssid.c_str());
        return false;
    }

    const std::string& outer_identity = item.anonymous_identity.empty()
        ? item.identity
        : item.anonymous_identity;

    if (!CheckEapResult(esp_eap_client_set_identity(
            reinterpret_cast<const unsigned char*>(outer_identity.data()), static_cast<int>(outer_identity.size())),
            "Set EAP identity") ||
        !CheckEapResult(esp_eap_client_set_username(
            reinterpret_cast<const unsigned char*>(item.identity.data()), static_cast<int>(item.identity.size())),
            "Set EAP username") ||
        !CheckEapResult(esp_eap_client_set_password(
            reinterpret_cast<const unsigned char*>(item.password.data()), static_cast<int>(item.password.size())),
            "Set EAP password")) {
        ResetEapConfiguration();
        return false;
    }

    // No CA certificate is configured for this profile, matching "do not validate".
    esp_eap_client_clear_ca_cert();
    if (!CheckEapResult(esp_eap_client_set_eap_methods(ESP_EAP_TYPE_PEAP),
                        "Set PEAP method") ||
        !CheckEapResult(esp_wifi_sta_enterprise_enable(),
                        "Enable enterprise authentication")) {
        ResetEapConfiguration();
        return false;
    }

    ESP_LOGI(TAG, "Configured PEAP/MSCHAPV2 authentication for SSID %s", item.ssid.c_str());
    return true;
}
