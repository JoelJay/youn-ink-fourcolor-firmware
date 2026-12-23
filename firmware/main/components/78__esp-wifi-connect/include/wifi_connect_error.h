#pragma once

#include <cstdint>

namespace wifi_connect_error {

// Standard 802.11 / ESP-IDF wifi_err_reason_t numeric values so this header
// remains host-testable without ESP-IDF headers.
constexpr uint8_t kReasonAuthExpire = 2;
constexpr uint8_t kReasonAuthLeave = 3;
constexpr uint8_t kReasonAssocExpire = 4;
constexpr uint8_t kReasonMicFailure = 14;
constexpr uint8_t kReason4WayHandshakeTimeout = 15;
constexpr uint8_t kReasonGroupKeyUpdateTimeout = 16;
constexpr uint8_t kReasonIeIn4WayDiffers = 17;
constexpr uint8_t kReasonPairwiseCipherInvalid = 19;
constexpr uint8_t kReasonAkmpInvalid = 20;
constexpr uint8_t kReasonIeee8021xAuthFailed = 23;
constexpr uint8_t kReasonInvalidPmkid = 53;
constexpr uint8_t kReasonNoApFound = 201;
constexpr uint8_t kReasonAuthFail = 202;
constexpr uint8_t kReasonHandshakeTimeout = 204;
constexpr uint8_t kReasonNoApFoundWCompatibleSecurity = 210;
constexpr uint8_t kReasonNoApFoundInAuthmodeThreshold = 211;
constexpr uint8_t kReasonNoApFoundInRssiThreshold = 212;

struct ConnectError {
    const char* code;
    const char* message;
};

inline bool IsAuthFailureReason(uint8_t reason) {
    switch (reason) {
        case kReasonAuthExpire:
        case kReasonAuthLeave:
        case kReasonAssocExpire:
        case kReasonMicFailure:
        case kReason4WayHandshakeTimeout:
        case kReasonGroupKeyUpdateTimeout:
        case kReasonIeIn4WayDiffers:
        case kReasonPairwiseCipherInvalid:
        case kReasonAkmpInvalid:
        case kReasonIeee8021xAuthFailed:
        case kReasonInvalidPmkid:
        case kReasonAuthFail:
        case kReasonHandshakeTimeout:
            return true;
        default:
            return false;
    }
}

inline bool IsApNotFoundReason(uint8_t reason) {
    switch (reason) {
        case kReasonNoApFound:
        case kReasonNoApFoundWCompatibleSecurity:
        case kReasonNoApFoundInAuthmodeThreshold:
        case kReasonNoApFoundInRssiThreshold:
            return true;
        default:
            return false;
    }
}

inline ConnectError ClassifyFailure(bool failed_event, bool associated, uint8_t disconnect_reason) {
    if (failed_event) {
        if (IsAuthFailureReason(disconnect_reason)) {
            return {"auth_failed", "Authentication failed. Please check the Wi-Fi password."};
        }
        if (IsApNotFoundReason(disconnect_reason)) {
            return {"ap_not_found", "Wi-Fi network not found. Please check the SSID and 2.4GHz availability."};
        }
        return {"connect_failed", "Failed to connect to the Wi-Fi network."};
    }

    if (associated) {
        return {"dhcp_timeout", "Connected to Wi-Fi, but obtaining an IP address timed out."};
    }

    return {"connect_failed", "Connection timed out. Please try again."};
}

}  // namespace wifi_connect_error
