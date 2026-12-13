#pragma once
#include <cstdint>

enum wifi_mode_t { WIFI_MODE_STA, WIFI_MODE_APSTA };
enum wifi_interface_t { WIFI_IF_AP };
enum wifi_auth_mode_t { WIFI_AUTH_OPEN, WIFI_AUTH_WPA2_PSK };
struct wifi_ap_config_t {
  uint8_t ssid[32], ssid_len, password[64], max_connection, channel;
  uint16_t beacon_interval;
  wifi_auth_mode_t authmode;
};
struct wifi_sta_list_t {
  int num;
  struct {
    uint8_t mac[6];
  } sta[2];
};
struct wifi_config_t {
  wifi_ap_config_t ap;
};
int esp_wifi_set_mode(wifi_mode_t mode);
int esp_wifi_set_config(wifi_interface_t iface, wifi_config_t *config);
int esp_wifi_get_config(wifi_interface_t iface, wifi_config_t *config);
int esp_wifi_ap_get_sta_list(wifi_sta_list_t *list);
