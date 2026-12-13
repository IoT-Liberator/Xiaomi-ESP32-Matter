#include "rvc_softap_radio.h"

namespace rvc_softap {
namespace {
esp_netif_t *active_ap;
bool started;
} // namespace

// Called with the radio stopped, after the broker selected RAM storage.
bool Configure(bool enabled) {
  Deactivate();
  if (!enabled)
    return esp_wifi_set_mode(WIFI_MODE_STA) == ESP_OK;

  auto *ap = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
  if (!ap)
    ap = esp_netif_create_default_wifi_ap();
  wifi_config_t config{};
  bool ok = ap && Settings(config.ap) && esp_wifi_set_mode(WIFI_MODE_APSTA) == ESP_OK &&
            esp_wifi_set_config(WIFI_IF_AP, &config) == ESP_OK;
  wifi_broker::Wipe(&config, sizeof(config));
  if (ok)
    active_ap = ap;
  return ok;
}

void Deactivate() {
  if (started)
    Close();
  started = false;
  active_ap = nullptr;
}

void WifiEvent(int32_t id) {
  if (!active_ap)
    return;
  if (id == WIFI_EVENT_AP_START && !started) {
    started = true;
    Open(active_ap);
  } else if (id == WIFI_EVENT_AP_STOP) {
    Deactivate();
  } else if (started && (id == WIFI_EVENT_AP_STACONNECTED || id == WIFI_EVENT_AP_STADISCONNECTED)) {
    Peer(id == WIFI_EVENT_AP_STACONNECTED);
  }
}

void IpEvent(int32_t id) {
  if (started && id == IP_EVENT_ASSIGNED_IP_TO_CLIENT)
    Addressed();
}
} // namespace rvc_softap
