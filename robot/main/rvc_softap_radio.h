#pragma once

#include "esp_wifi_default.h"
#include "rvc_softap.h"
#include <esp_event.h>
#include <esp_netif.h>
#include <esp_wifi.h>

#if !defined(CONFIG_ESP_WIFI_SOFTAP_SUPPORT) || !defined(CONFIG_LWIP_DHCPS)
#error "SoftAP requires both ESP_WIFI_SOFTAP_SUPPORT and LWIP_DHCPS"
#endif

namespace rvc_softap {
// Transport-specific entry points. Register only on the AP interface.
bool Settings(wifi_ap_config_t &config);
void Open(esp_netif_t *ap);
void Close();
void Peer(bool joined);
void Addressed();
} // namespace rvc_softap
