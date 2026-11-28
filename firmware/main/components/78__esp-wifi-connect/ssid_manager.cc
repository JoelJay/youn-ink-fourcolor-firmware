#include "ssid_manager.h"
#include "wifi_manager.h"

#include <algorithm>
#include <utility>
#include <esp_log.h>
#include <nvs_flash.h>

#define TAG "SsidManager"
#define NVS_NAMESPACE "wifi"
#define MAX_WIFI_SSID_COUNT 10

namespace {

std::string IndexedKey(const char* base, int index) {
    return index == 0 ? std::string(base) : std::string(base) + std::to_string(index);
}

bool ReadNvsString(nvs_handle_t nvs, const std::string& key, std::string* value) {
    size_t length = 0;
    if (nvs_get_str(nvs, key.c_str(), nullptr, &length) != ESP_OK || length == 0) {
        return false;
    }
    std::vector<char> buffer(length);
    if (nvs_get_str(nvs, key.c_str(), buffer.data(), &length) != ESP_OK) {
        return false;
    }
    *value = buffer.data();
    return true;
}

}  // namespace

SsidManager::SsidManager() {
    LoadFromNvs();
}

SsidManager::~SsidManager() {
}

void SsidManager::Clear() {
    ssid_list_.clear();
    SaveToNvs();
    WifiManager::GetInstance().ClearFastReconnectCache("ssid_changed");
    WifiManager::GetInstance().ClearIpFastCache("ssid_changed");
}

void SsidManager::LoadFromNvs() {
    ssid_list_.clear();

    // Old entries only contain SSID/password; missing auth fields remain personal Wi-Fi.
    nvs_handle_t nvs_handle;
    auto ret = nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs_handle);
    if (ret == ESP_OK) {
        for (int i = 0; i < MAX_WIFI_SSID_COUNT; i++) {
            SsidItem item;
            if (!ReadNvsString(nvs_handle, IndexedKey("ssid", i), &item.ssid) ||
                !ReadNvsString(nvs_handle, IndexedKey("password", i), &item.password)) {
                continue;
            }

            uint8_t auth_type = static_cast<uint8_t>(WifiAuthType::Personal);
            nvs_get_u8(nvs_handle, IndexedKey("auth", i).c_str(), &auth_type);
            if (auth_type == static_cast<uint8_t>(WifiAuthType::EnterprisePeapMschapv2)) {
                item.auth_type = WifiAuthType::EnterprisePeapMschapv2;
                ReadNvsString(nvs_handle, IndexedKey("identity", i), &item.identity);
                ReadNvsString(nvs_handle, IndexedKey("anonymous", i), &item.anonymous_identity);
            }
            if (item.IsEnterprise() && (item.identity.empty() || item.password.empty())) {
                ESP_LOGW(TAG, "Ignoring incomplete enterprise credentials for SSID %s", item.ssid.c_str());
                continue;
            }
            ssid_list_.push_back(std::move(item));
        }
        nvs_close(nvs_handle);
    } else {
        ESP_LOGW(TAG, "NVS namespace %s doesn't exist", NVS_NAMESPACE);
    }

    // 编译时预设WiFi：NVS为空时自动添加
#ifdef CONFIG_DEFAULT_WIFI_SSID
    if (ssid_list_.empty() && CONFIG_DEFAULT_WIFI_SSID[0] != '\0') {
        ESP_LOGI(TAG, "No saved WiFi, using preset SSID: %s", CONFIG_DEFAULT_WIFI_SSID);
        ssid_list_.push_back({CONFIG_DEFAULT_WIFI_SSID, CONFIG_DEFAULT_WIFI_PASSWORD});
    }
#endif
}

void SsidManager::SaveToNvs() {
    nvs_handle_t nvs_handle;
    ESP_ERROR_CHECK(nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle));
    for (int i = 0; i < MAX_WIFI_SSID_COUNT; i++) {
        const std::string ssid_key = IndexedKey("ssid", i);
        const std::string password_key = IndexedKey("password", i);
        const std::string auth_key = IndexedKey("auth", i);
        const std::string identity_key = IndexedKey("identity", i);
        const std::string anonymous_key = IndexedKey("anonymous", i);

        if (i < ssid_list_.size()) {
            const auto& item = ssid_list_[i];
            nvs_set_str(nvs_handle, ssid_key.c_str(), item.ssid.c_str());
            nvs_set_str(nvs_handle, password_key.c_str(), item.password.c_str());
            nvs_set_u8(nvs_handle, auth_key.c_str(), static_cast<uint8_t>(item.auth_type));
            if (item.IsEnterprise()) {
                nvs_set_str(nvs_handle, identity_key.c_str(), item.identity.c_str());
                nvs_set_str(nvs_handle, anonymous_key.c_str(), item.anonymous_identity.c_str());
            } else {
                nvs_erase_key(nvs_handle, identity_key.c_str());
                nvs_erase_key(nvs_handle, anonymous_key.c_str());
            }
        } else {
            nvs_erase_key(nvs_handle, ssid_key.c_str());
            nvs_erase_key(nvs_handle, password_key.c_str());
            nvs_erase_key(nvs_handle, auth_key.c_str());
            nvs_erase_key(nvs_handle, identity_key.c_str());
            nvs_erase_key(nvs_handle, anonymous_key.c_str());
        }
    }
    nvs_commit(nvs_handle);
    nvs_close(nvs_handle);
}

void SsidManager::AddSsid(const std::string& ssid, const std::string& password) {
    AddSsid({ssid, password});
}

void SsidManager::AddSsid(const SsidItem& new_item) {
    for (auto& item : ssid_list_) {
        if (item.ssid == new_item.ssid) {
            ESP_LOGW(TAG, "SSID %s already exists, overwrite it", new_item.ssid.c_str());
            bool changed = item.password != new_item.password ||
                item.auth_type != new_item.auth_type ||
                item.identity != new_item.identity ||
                item.anonymous_identity != new_item.anonymous_identity;
            item = new_item;
            SaveToNvs();
            if (changed) {
                WifiManager::GetInstance().ClearFastReconnectCache("ssid_changed");
                WifiManager::GetInstance().ClearIpFastCache("ssid_changed");
            }
            return;
        }
    }

    if (ssid_list_.size() >= MAX_WIFI_SSID_COUNT) {
        ESP_LOGW(TAG, "SSID list is full, pop one");
        ssid_list_.pop_back();
    }
    // Add the new ssid to the front of the list
    ssid_list_.insert(ssid_list_.begin(), new_item);
    SaveToNvs();
    WifiManager::GetInstance().ClearFastReconnectCache("ssid_changed");
    WifiManager::GetInstance().ClearIpFastCache("ssid_changed");
}

void SsidManager::RemoveSsid(int index) {
    if (index < 0 || index >= ssid_list_.size()) {
        ESP_LOGW(TAG, "Invalid index %d", index);
        return;
    }
    ssid_list_.erase(ssid_list_.begin() + index);
    SaveToNvs();
}

void SsidManager::SetDefaultSsid(int index) {
    if (index < 0 || index >= ssid_list_.size()) {
        ESP_LOGW(TAG, "Invalid index %d", index);
        return;
    }
    // Move the ssid at index to the front of the list
    auto item = ssid_list_[index];
    ssid_list_.erase(ssid_list_.begin() + index);
    ssid_list_.insert(ssid_list_.begin(), item);
    SaveToNvs();
}
