#ifndef WIFI_ENTERPRISE_H
#define WIFI_ENTERPRISE_H

#include "ssid_manager.h"

// Applies or clears station EAP state before esp_wifi_connect().
bool ConfigureWifiAuthentication(const SsidItem& item);

#endif // WIFI_ENTERPRISE_H
