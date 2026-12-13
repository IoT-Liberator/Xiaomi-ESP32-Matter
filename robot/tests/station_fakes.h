// Isolated driver, CHIP and KVS doubles. No devices or network I/O.

#include "rvc_station.h"
#include <cassert>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <vector>
#include <string>
#include <algorithm>
#include <zlib.h>
using Bytes = std::vector<uint8_t>;
using esp_err_t = int;
using CHIP_ERROR=int;
enum { ESP_FAIL = -1, CHIP_ERROR_INCORRECT_STATE = 8, CHIP_ERROR_INTERNAL=3, STORAGE_FAILURE=4, CHIP_ERROR_PERSISTED_STORAGE_VALUE_NOT_FOUND=2 };
enum { CHIP_NO_ERROR=0, ESP_OK=0, WIFI_IF_STA=1, UART_NUM_0=0, CHIP_DEVICE_CONFIG_DISCOVERY_TIMEOUT_SECS=900 };
struct wifi_sta_config_t { uint8_t ssid[32]; uint8_t password[64]; };
struct wifi_config_t { wifi_sta_config_t sta; };
wifi_config_t radio{};
bool station_write_ok=true, uart_busy=false, station_read_ok=true, start_ok=true;
struct esp_netif_ip_info_t { struct { unsigned addr; } ip; };
struct esp_ip6_addr_t {};
bool ip4_ready, ip6_ready, if_up, open_ok;
int* esp_netif_get_handle_from_ifkey(const char* key) {
  static int iface;
  return !std::strcmp(key, "WIFI_STA_DEF") ? &iface : nullptr;
}
bool esp_netif_is_netif_up(int*) { return if_up; }
int esp_netif_get_ip_info(int*, esp_netif_ip_info_t *v) { v->ip.addr=ip4_ready; return ESP_OK; }
int esp_netif_get_ip6_linklocal(int*,esp_ip6_addr_t*) { return ip6_ready ? ESP_OK : ESP_FAIL; }
int esp_netif_get_ip6_global(int*,esp_ip6_addr_t*) { return ESP_FAIL; }
int writes=0, starts=0, opens=0, rx=0;
Bytes fifo;
std::vector<std::string> events;
int esp_wifi_get_config(int mode, wifi_config_t* cfg) {
  assert(mode==WIFI_IF_STA);
  if (!station_read_ok) return -1;
  *cfg=radio; return ESP_OK;
}
int esp_wifi_set_config(int mode, const wifi_config_t* cfg) {
  assert(mode==WIFI_IF_STA); ++writes;
  if (!station_write_ok) return -1;
  radio=*cfg; return ESP_OK;
}
// This fixture verifies the public message, independently of IDF decoration.
#define RVC_LOG(level, fmt, ...) station_log(fmt "\n", ##__VA_ARGS__)
int station_log(const char* fmt, ...) {
  std::string s(fmt);
  assert(s.find("%s") == std::string::npos);
  events.push_back(s);
  return 0;
}
static uint32_t esp_rom_crc32_le(uint32_t crc, const uint8_t* p, uint32_t n) {
  crc=~crc;
  for(uint32_t i=0;i<n;++i) {
    crc ^= p[i];
    for(int j=0;j<8;++j) crc=(crc>>1)^(crc&1 ? 0xedb88320u : 0u);
  }
  return ~crc;
}
bool uart_is_driver_installed(int n) { assert(n==0); return uart_busy; }
int* UART_LL_GET_HW(int n) { assert(n==0); return &rx; }
void uart_ll_rxfifo_rst(int*) { fifo.clear(); }
size_t uart_ll_get_rxfifo_len(int*) { return fifo.size(); }
void uart_ll_read_rxfifo(int*, uint8_t* p, size_t n) {
 assert(fifo.size()==n); std::memcpy(p, fifo.data(), n); fifo.clear();
}
namespace chip {
namespace Crypto {
void ClearSecretData(uint8_t* p, size_t n) { std::memset(p,0,n); }
template<size_t N> void ClearSecretData(uint8_t (&p)[N]) { std::memset(p,0,N); }
}
namespace System::Clock { using Seconds32 = uint32_t; }
enum class CommissioningWindowAdvertisement { kDnssdOnly };
struct Server {
 bool fabrics=false,safe=true,opened=true;
 static Server& GetInstance() { static Server srv; return srv; }
 Server& GetFabricTable() { return *this; }
 Server& GetFailSafeContext() { return *this; }
 Server& GetCommissioningWindowManager() { return *this; }
 int FabricCount() { return fabrics; }
 bool IsFailSafeFullyDisarmed() { return safe; }
 bool IsCommissioningWindowOpen() { return opened; }
 int OpenBasicCommissioningWindow(uint32_t, CommissioningWindowAdvertisement how) {
   assert(how==CommissioningWindowAdvertisement::kDnssdOnly); ++opens;
   if (!open_ok) return CHIP_ERROR_INTERNAL;
   opened=true; return CHIP_NO_ERROR;
 }
};
namespace DeviceLayer {
struct ConnectivityManager {
 enum { kWiFiStationMode_Enabled=1 };
 bool provisioned=false;
 bool IsWiFiStationProvisioned() { return provisioned; }
 int SetWiFiStationMode(int m) { assert(m==kWiFiStationMode_Enabled); ++starts; return start_ok ? CHIP_NO_ERROR : CHIP_ERROR_INTERNAL; }
};
ConnectivityManager& ConnectivityMgr() { static ConnectivityManager c; return c; }
}}

namespace chip {
namespace DeviceLayer::PersistedStorage {
struct Kvs {
 std::vector<uint8_t> data;
 bool writable=true;
 int Get(const char* key, void* out, size_t n, size_t* used) {
   assert(std::string(key)=="rvc-sta-v1");
   if (data.empty()) return CHIP_ERROR_PERSISTED_STORAGE_VALUE_NOT_FOUND;
   if (data.size()>n) return STORAGE_FAILURE;
   *used=data.size(); std::memcpy(out,data.data(),data.size()); return CHIP_NO_ERROR;
 }
 int Put(const char* key, const void* p, size_t n) {
   assert(std::string(key)=="rvc-sta-v1");
   if (!writable) return STORAGE_FAILURE;
   const auto* start=static_cast<const uint8_t*>(p); data.assign(start,start+n);
   return CHIP_NO_ERROR;
 }
 int Delete(const char* key) {
   assert(std::string(key)=="rvc-sta-v1");
   if (!writable) return STORAGE_FAILURE;
   if (data.empty()) return CHIP_ERROR_PERSISTED_STORAGE_VALUE_NOT_FOUND;
   data.clear(); return CHIP_NO_ERROR;
 }
};
Kvs& KeyValueStoreMgr() { static Kvs fake; return fake; }
}}
