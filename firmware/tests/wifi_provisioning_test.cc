// Host regression test: c++ -std=c++17 -fsanitize=address,undefined \
//   -I main/components/78__esp-wifi-connect/include tests/wifi_provisioning_test.cc \
//   -o /tmp/wifi_provisioning_test && /tmp/wifi_provisioning_test
#include "wifi_connect_error.h"
#include "wifi_credentials.h"
#include "wifi_request_body.h"
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#ifdef WIFI_TEST_JSON
#include "cJSON.h"
#endif

struct Station {
    uint8_t ssid[32];
    uint8_t password[64];
    uint8_t guard = 0xA5;
};

int main() {
    Station station{};
    const std::string full_ssid(32, 'S'), psk(64, 'a');
    assert(wifi_credentials::Assign(station, full_ssid, psk));
    assert(memcmp(station.ssid, full_ssid.data(), 32) == 0);
    assert(memcmp(station.password, psk.data(), 64) == 0);
    assert(station.guard == 0xA5);
    assert(wifi_credentials::Assign(station, "家里的无线网络", "password"));
    assert(wifi_credentials::Assign(station, "Home\"WiFi\\", ""));
    assert(station.password[0] == 0 && station.password[63] == 0);
    assert(wifi_credentials::Valid("Home", std::string(63, 'x')));
    assert(!wifi_credentials::Valid("", "password"));
    assert(!wifi_credentials::Valid(std::string(33, 'x'), "password"));
    assert(!wifi_credentials::Valid("Home", std::string(64, 'z')));
    assert(!wifi_credentials::Valid("Home", std::string(65, 'a')));
    assert(!wifi_credentials::Valid("Home", "short"));
    assert(!wifi_credentials::Valid(std::string("a\0b", 3), "password"));

    const std::string body = R"({"ssid":"Home","password":"password"})";
    for (size_t chunk = 1; chunk <= body.size(); ++chunk) {
        std::string buffer(body.size() + 1, '?');
        size_t offset = 0;
        int result = ReadWifiRequestBody(buffer.data(), body.size(),
            [&](char* out, size_t remaining) {
                size_t count = std::min(chunk, remaining);
                memcpy(out, body.data() + offset, count);
                offset += count;
                return static_cast<int>(count);
            });
        assert(result == 0 && std::string(buffer.c_str()) == body);
    }
    char output[20]{};
    assert(ReadWifiRequestBody(output, 10, [](char*, size_t) { return 0; }) != 0);
    assert(ReadWifiRequestBody(output, 10, [](char*, size_t) { return -3; }) == -3);

    // Verify Wi-Fi disconnect reason classification
    {
        auto auth1 = wifi_connect_error::ClassifyFailure(true, false, wifi_connect_error::kReasonAuthFail);
        assert(std::string(auth1.code) == "auth_failed");
        auto auth2 = wifi_connect_error::ClassifyFailure(true, false, wifi_connect_error::kReason4WayHandshakeTimeout);
        assert(std::string(auth2.code) == "auth_failed");
        auto auth3 = wifi_connect_error::ClassifyFailure(true, false, wifi_connect_error::kReasonHandshakeTimeout);
        assert(std::string(auth3.code) == "auth_failed");

        auto not_found1 = wifi_connect_error::ClassifyFailure(true, false, wifi_connect_error::kReasonNoApFound);
        assert(std::string(not_found1.code) == "ap_not_found");
        auto not_found2 = wifi_connect_error::ClassifyFailure(true, false, wifi_connect_error::kReasonNoApFoundWCompatibleSecurity);
        assert(std::string(not_found2.code) == "ap_not_found");

        auto dhcp = wifi_connect_error::ClassifyFailure(false, true, 0);
        assert(std::string(dhcp.code) == "dhcp_timeout");

        auto timeout = wifi_connect_error::ClassifyFailure(false, false, 0);
        assert(std::string(timeout.code) == "connect_failed");

        auto other_disconnect = wifi_connect_error::ClassifyFailure(true, false, 1);
        assert(std::string(other_disconnect.code) == "connect_failed");
    }
#ifdef WIFI_TEST_JSON
    // Exercise the same cJSON serialization used by scan and saved-list replies.
    for (const std::string& name : {std::string("Home\"WiFi"), std::string("Home\\WiFi"),
                                   std::string("家里的无线网络"), std::string(32, '"')}) {
        cJSON* record = cJSON_CreateObject();
        cJSON_AddStringToObject(record, "ssid", name.c_str());
        cJSON_AddNumberToObject(record, "rssi", -40);
        cJSON_AddNumberToObject(record, "authmode", 3);
        char* text = cJSON_PrintUnformatted(record);
        cJSON* decoded = cJSON_Parse(text);
        assert(decoded && name == cJSON_GetObjectItemCaseSensitive(decoded, "ssid")->valuestring);
        cJSON_Delete(decoded);
        cJSON_free(text);
        cJSON_Delete(record);
        cJSON* list = cJSON_CreateArray();
        cJSON_AddItemToArray(list, cJSON_CreateString(name.c_str()));
        text = cJSON_PrintUnformatted(list);
        decoded = cJSON_Parse(text);
        assert(decoded && name == cJSON_GetArrayItem(decoded, 0)->valuestring);
        cJSON_Delete(decoded);
        cJSON_free(text);
        cJSON_Delete(list);
    }
    std::cout << "Special SSID JSON round trips passed\n";
#endif
    std::cout << "WiFi credential boundaries and fragmented requests passed\n";
}
