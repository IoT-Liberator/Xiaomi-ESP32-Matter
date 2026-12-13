#pragma once
#include <cstdint>

constexpr int ESP_OK = 0;
struct esp_netif_t {};
struct esp_ip4_addr_t {
  uint32_t addr;
};
struct esp_netif_ip_info_t {
  esp_ip4_addr_t ip;
};
struct esp_netif_pair_mac_ip_t {
  uint8_t mac[6];
  esp_ip4_addr_t ip;
};

esp_netif_t *esp_netif_get_handle_from_ifkey(const char *key);
int esp_netif_get_ip_info(esp_netif_t *ap, esp_netif_ip_info_t *info);
int esp_netif_dhcps_get_clients_by_mac(esp_netif_t *ap, int count, esp_netif_pair_mac_ip_t *leases);
