#pragma once
// Narrow host ABI fixture. Production driver code is included unchanged below it.
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <new>
#include <string>
#include <vector>
using CHIP_ERROR = int;
constexpr int CHIP_NO_ERROR = 0, CHIP_ERROR_INCORRECT_STATE = 1,
              CHIP_ERROR_PERSISTED_STORAGE_FAILED = 2, CHIP_ERROR_INTERNAL = 3,
              CHIP_ERROR_PERSISTED_STORAGE_VALUE_NOT_FOUND = 4, CHIP_ERROR_NO_MEMORY = 5;
#define VerifyOrReturnError(condition, error)                                                      \
  do {                                                                                             \
    if (!(condition))                                                                              \
      return (error);                                                                              \
  } while (0)
#define ReturnErrorOnFailure(call)                                                                 \
  do {                                                                                             \
    auto error_ = (call);                                                                          \
    if (error_ != 0)                                                                               \
      return error_;                                                                               \
  } while (0)
#define VerifyOrDie(condition) assert(condition)
// The last line logged, formatted, for tests that check a reason.
inline char test_last_log[256];
inline void test_log(const char *, const char *format, ...) {
  va_list args;
  va_start(args, format);
  vsnprintf(test_last_log, sizeof test_last_log, format, args);
  va_end(args);
}
#define ESP_LOGE(...) test_log(__VA_ARGS__)
#define ESP_LOGW(...) test_log(__VA_ARGS__)
using esp_err_t = int;
using nvs_handle_t = unsigned;
constexpr int ESP_OK = 0, ESP_ERR_NVS_NOT_FOUND = 1, ESP_ERR_WIFI_NOT_STARTED = 2;
constexpr int NVS_READWRITE = 1;
constexpr int NVS_READONLY = 0, WIFI_STORAGE_RAM = 0, WIFI_IF_STA = 0;
constexpr int WIFI_FAST_SCAN = 0, WIFI_ALL_CHANNEL_SCAN = 1, WIFI_CONNECT_AP_BY_SIGNAL = 0,
              WIFI_CONNECT_AP_BY_SECURITY = 1;
using wifi_mode_t = int;
constexpr int WIFI_MODE_NULL = 0, WIFI_MODE_STA = 1, WIFI_MODE_AP = 2, WIFI_MODE_APSTA = 3;
constexpr int ESP_ERR_INVALID_ARG = 0x102;
using wifi_auth_mode_t = int;
constexpr int WIFI_AUTH_OPEN = 0, WIFI_AUTH_WPA2_PSK = 3, WIFI_AUTH_WPA_WPA2_PSK = 4,
              WIFI_AUTH_WPA3_PSK = 6, WIFI_AUTH_WPA2_WPA3_PSK = 7;
using wifi_sae_pwe_method_t = int;
// ESP-IDF 6's numbering; a station that never stored a policy reports WPA3_SAE_PWE_BOTH.
constexpr int WPA3_SAE_PWE_UNSPECIFIED = 0, WPA3_SAE_PWE_HUNT_AND_PECK = 1,
              WPA3_SAE_PWE_HASH_TO_ELEMENT = 2, WPA3_SAE_PWE_BOTH = 3;
struct wifi_config_t {
  struct {
    uint8_t ssid[32]{}, password[64]{}, bssid[6]{}, channel = 0;
    uint16_t listen_interval = 0;
    int scan_method = 0, sort_method = 0;
    struct {
      int8_t rssi = 0;
      int authmode = 0;
    } threshold;
    struct {
      bool capable = false, required = false;
    } pmf_cfg;
    bool bssid_set = false, rm_enabled = false, btm_enabled = false, mbo_enabled = false,
         ft_enabled = false, owe_enabled = false, transition_disable = false;
    unsigned reserved1 = 0, sae_pk_mode = 0, he_dcm_set = 0, he_dcm_max_constellation_tx = 0,
             he_dcm_max_constellation_rx = 0, he_mcs9_enabled = 0, he_su_beamformee_disabled = 0,
             he_trig_su_bmforming_feedback_disabled = 0,
             he_trig_mu_bmforming_partial_feedback_disabled = 0, he_trig_cqi_feedback_disabled = 0,
             vht_su_beamformee_disabled = 0, vht_mu_beamformee_disabled = 0, vht_mcs8_enabled = 0,
             reserved2 = 0;
    int sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    uint8_t failure_retry_cnt = 0, sae_h2e_identifier[32]{};
  } sta;
};
struct wifi_ap_record_t {
  uint8_t ssid[33]{};
};
struct wifi_scan_config_t {
  uint8_t *ssid = nullptr;
  bool show_hidden = false;
};
constexpr const char *WIFI_EVENT = "wifi", *IP_EVENT = "ip";
constexpr int WIFI_EVENT_SCAN_DONE = 1, WIFI_EVENT_STA_STOP = 2, WIFI_EVENT_STA_START = 3,
              WIFI_EVENT_STA_CONNECTED = 4, WIFI_EVENT_STA_DISCONNECTED = 5,
              IP_EVENT_STA_GOT_IP = 6, IP_EVENT_GOT_IP6 = 7, IP_EVENT_STA_LOST_IP = 8;
constexpr int WIFI_REASON_MIC_FAILURE = 14, WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT = 15,
              WIFI_REASON_NO_AP_FOUND = 201, WIFI_REASON_AUTH_FAIL = 202,
              WIFI_REASON_HANDSHAKE_TIMEOUT = 204;
namespace fixture {
// Matter's fabrics, its fail-safe and the work queued for the CHIP task.
inline unsigned fabrics = 0;
inline bool failsafe = false, fail_cleanup = false;
inline int schedule_work_error = 0;
inline void (*work)(intptr_t) = nullptr;
inline uint64_t now = 0;
inline wifi_config_t config;
// The driver's mode. The stock firmware leaves its soft-AP mode in the driver's NVS, and the SDK
// adds the station to it; this image is built without a soft-AP.
inline int mode = WIFI_MODE_STA;
inline bool started = false, associated = false, marker = false, fail_write = false,
            record_present = false;
inline unsigned starts = 0, stops = 0, connects = 0, clears = 0;
inline int wifi_error = 0, connect_error = 0, timer_error = 0, schedule_error = 0;
inline bool factory = false;
inline bool persist_on_error = false;
inline bool ota_pending = false;
inline bool storage_room = true;
inline uint32_t address = 1; // the station's IPv4 address; 0: none
inline int factory_error = 0;
inline int region_error = ESP_ERR_NVS_NOT_FOUND; // a record without a region
inline uint16_t region = 0;
inline char country[3] = "";
inline int country_error = 0;
inline bool country_stuck = false;
inline unsigned countries = 0;
inline wifi_broker::Blob record;
inline std::map<std::string, std::vector<uint8_t>> legacy;
// The Xiaomi enrollment record (namespace `xiaomi`), when `factory` is set; region aside.
inline std::map<std::string, std::vector<uint8_t>> xiaomi;
inline int xiaomi_write_error = 0;
inline unsigned xiaomi_writes = 0;
// What the hardware RNG gives, in order; an empty queue gives bytes from a counter.
inline std::vector<std::vector<uint8_t>> random;
inline uint8_t random_counter = 0;
inline void enrollment_record() {
  xiaomi.clear();
  xiaomi["lan_token"] = std::vector<uint8_t>(16, 0x42);
  xiaomi["account_uid"] = {42, 0, 0, 0, 0, 0, 0, 0};
  xiaomi["cloud_enabled"] = {1};
}
struct Restart {};
} // namespace fixture
inline int64_t esp_timer_get_time() { return fixture::now * 1000; }
[[noreturn]] inline void esp_restart() { throw fixture::Restart{}; }
inline int esp_wifi_set_storage(int) { return fixture::wifi_error; }
inline int esp_wifi_set_config(int, const wifi_config_t *c) {
  fixture::config = *c;
  // The driver's documented changes (ESP-IDF 6, wifi_scan_threshold_t).
  auto &t = fixture::config.sta.threshold;
  if (t.rssi >= 0)
    t.rssi = -127;
  if (t.authmode == WIFI_AUTH_OPEN &&
      strnlen(reinterpret_cast<const char *>(fixture::config.sta.password), 64) >= 8)
    t.authmode = WIFI_AUTH_WPA2_PSK;
  else if (t.authmode == WIFI_AUTH_WPA_WPA2_PSK)
    t.authmode = WIFI_AUTH_WPA2_PSK;
  else if (t.authmode == WIFI_AUTH_WPA2_WPA3_PSK)
    t.authmode = WIFI_AUTH_WPA3_PSK;
  // wifi_sta_config_t.listen_interval: "Defaults to 3 if set to 0"; read back as 3.
  if (!fixture::config.sta.listen_interval)
    fixture::config.sta.listen_interval = 3;
  // wifi_sta_config_t.pmf_cfg.capable is deprecated: the driver always reads it back as set.
  fixture::config.sta.pmf_cfg.capable = true;
  return fixture::wifi_error;
}
inline int esp_wifi_get_config(int, wifi_config_t *c) {
  *c = fixture::config;
  return fixture::wifi_error;
}
inline int esp_wifi_set_country_code(const char *country, bool automatic) {
  assert(strlen(country) == 2 && !automatic);
  if (fixture::country_error)
    return fixture::country_error;
  // The driver keeps what it supports; the fixture can pretend it kept something else.
  memcpy(fixture::country, fixture::country_stuck ? "01" : country, 3);
  ++fixture::countries;
  return 0;
}
inline int esp_wifi_get_country_code(char *country) {
  memcpy(country, fixture::country, 3);
  return ESP_OK;
}

inline int esp_wifi_get_mode(wifi_mode_t *mode) {
  *mode = fixture::mode;
  return fixture::wifi_error;
}
inline int esp_wifi_set_mode(wifi_mode_t mode) {
  if (!fixture::wifi_error)
    fixture::mode = mode;
  return fixture::wifi_error;
}
inline int esp_wifi_start() {
  if (fixture::mode & WIFI_MODE_AP)
    return ESP_ERR_INVALID_ARG; // CONFIG_ESP_WIFI_SOFTAP_SUPPORT=n
  fixture::started = true;
  ++fixture::starts;
  return fixture::wifi_error;
}
inline int esp_wifi_stop() {
  ++fixture::stops;
  if (!fixture::started)
    return ESP_ERR_WIFI_NOT_STARTED;
  fixture::started = fixture::associated = false;
  return fixture::wifi_error;
}
inline int esp_wifi_connect() {
  ++fixture::connects;
  return fixture::connect_error ? fixture::connect_error : fixture::wifi_error;
}
inline int esp_wifi_sta_get_ap_info(wifi_ap_record_t *ap) {
  memcpy(ap->ssid, fixture::config.sta.ssid, 32);
  return fixture::associated ? 0 : 1;
}
inline int esp_wifi_scan_start(wifi_scan_config_t *, bool) { return fixture::wifi_error; }
inline int esp_wifi_scan_stop() { return 0; }
inline int esp_wifi_clear_ap_list() {
  ++fixture::clears;
  return 0;
}
inline int esp_wifi_scan_get_ap_num(uint16_t *n) {
  *n = 3;
  return 0;
}
inline int nvs_open_from_partition(const char *, const char *, int mode, nvs_handle_t *) {
  if (mode == NVS_READWRITE && !fixture::factory && !fixture::xiaomi_write_error) {
    fixture::factory = true; // NVS creates the namespace
    fixture::xiaomi.clear();
  }
  return fixture::factory ? fixture::factory_error : ESP_ERR_NVS_NOT_FOUND;
}
// This chip's identity from its eFuses (main/xiaomi_identity.h); `identity` false: invalid.
namespace fixture {
inline bool identity = true;
}
inline bool xiaomi_identity_did(uint64_t *did) {
  *did = 0x0123456789ull;
  return fixture::identity;
}
inline bool xiaomi_identity_mac(uint8_t mac[6]) {
  for (int i = 0; i < 6; ++i)
    mac[i] = uint8_t(0x10 + i);
  return fixture::identity;
}
template <typename T> int fixture_set(const char *key, T value) {
  if (fixture::xiaomi_write_error)
    return fixture::xiaomi_write_error;
  ++fixture::xiaomi_writes;
  auto *bytes = reinterpret_cast<const uint8_t *>(&value);
  fixture::xiaomi[key].assign(bytes, bytes + sizeof(value));
  if (!strcmp(key, "region")) {
    fixture::region = uint16_t(value);
    fixture::region_error = 0;
  }
  return 0;
}
inline int nvs_set_u64(nvs_handle_t, const char *key, uint64_t value) {
  return fixture_set(key, value);
}
inline int nvs_set_u8(nvs_handle_t, const char *key, uint8_t value) {
  return fixture_set(key, value);
}
inline int nvs_set_u16(nvs_handle_t, const char *key, uint16_t value) {
  return fixture_set(key, value);
}
inline int nvs_get_blob(nvs_handle_t, const char *key, void *out, size_t *size) {
  auto found = fixture::xiaomi.find(key);
  if (found == fixture::xiaomi.end())
    return ESP_ERR_NVS_NOT_FOUND;
  if (!out) { // As ESP-IDF: the length alone.
    *size = found->second.size();
    return 0;
  }
  if (*size < found->second.size())
    return 3;
  memcpy(out, found->second.data(), found->second.size());
  *size = found->second.size();
  return 0;
}
inline int nvs_get_u64(nvs_handle_t, const char *key, uint64_t *out) {
  auto found = fixture::xiaomi.find(key);
  if (found == fixture::xiaomi.end())
    return ESP_ERR_NVS_NOT_FOUND;
  memcpy(out, found->second.data(), sizeof(*out));
  return 0;
}
inline int nvs_set_blob(nvs_handle_t, const char *key, const void *value, size_t size) {
  if (fixture::xiaomi_write_error)
    return fixture::xiaomi_write_error;
  ++fixture::xiaomi_writes;
  auto *bytes = static_cast<const uint8_t *>(value);
  fixture::xiaomi[key].assign(bytes, bytes + size);
  return 0;
}
inline int nvs_erase_key(nvs_handle_t, const char *key) {
  if (fixture::xiaomi_write_error)
    return fixture::xiaomi_write_error;
  ++fixture::xiaomi_writes;
  return fixture::xiaomi.erase(key) ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
}
inline int nvs_commit(nvs_handle_t) { return fixture::xiaomi_write_error; }
inline void esp_fill_random(void *buffer, size_t size) {
  auto *bytes = static_cast<uint8_t *>(buffer);
  if (!fixture::random.empty()) {
    assert(fixture::random.front().size() == size);
    memcpy(bytes, fixture::random.front().data(), size);
    fixture::random.erase(fixture::random.begin());
    return;
  }
  for (size_t i = 0; i < size; ++i)
    bytes[i] = ++fixture::random_counter;
}
inline int nvs_get_u16(nvs_handle_t, const char *key, uint16_t *out) {
  assert(!strcmp(key, "region"));
  *out = fixture::region;
  return fixture::region_error;
}
inline int nvs_get_u8(nvs_handle_t, const char *key, uint8_t *out) {
  auto found = fixture::xiaomi.find(key);
  if (found == fixture::xiaomi.end())
    return ESP_ERR_NVS_NOT_FOUND;
  *out = found->second[0];
  return 0;
}
inline void nvs_close(nvs_handle_t) {}
struct esp_netif_ip_info_t {
  struct {
    uint32_t addr = 1;
  } ip;
};
inline void *esp_netif_get_handle_from_ifkey(const char *) { return reinterpret_cast<void *>(1); }
inline bool esp_netif_is_netif_up(void *) { return fixture::associated; }
inline int esp_netif_get_ip_info(void *, esp_netif_ip_info_t *out) {
  *out = {};
  out->ip.addr = fixture::address;
  return 0;
}

namespace chip {
struct ByteSpan {
  const uint8_t *p = nullptr;
  size_t n = 0;
  ByteSpan() = default;
  ByteSpan(const uint8_t *p_, size_t n_) : p(p_), n(n_) {}
  const uint8_t *data() const { return p; }
  size_t size() const { return n; }
  bool empty() const { return !n; }
};
struct CharSpan {};
struct MutableCharSpan {
  void reduce_size(size_t) {}
};
template <class T> struct Optional {
  T value;
};
template <class T> Optional<T> MakeOptional(T t) { return {t}; }
namespace System {
namespace Clock {
struct Milliseconds32 {
  explicit Milliseconds32(unsigned) {}
};
} // namespace Clock
struct Layer {
  int StartTimer(Clock::Milliseconds32, void (*)(Layer *, void *), void *) {
    return fixture::timer_error;
  }
  void CancelTimer(void (*)(Layer *, void *), void *) {}
};
} // namespace System
namespace DeviceLayer {
namespace DeviceEventType {
constexpr int kESPSystemEvent = 1;
}
struct ChipDeviceEvent {
  int Type = DeviceEventType::kESPSystemEvent;
  struct {
    struct {
      const char *Base = nullptr;
      int Id = 0;
      struct {
        struct {
          void *esp_netif = reinterpret_cast<void *>(1);
          esp_netif_ip_info_t ip_info;
        } IpGotIp;
        struct {
          void *esp_netif = reinterpret_cast<void *>(1);
          struct {
            struct {
              uint32_t addr[4]{1, 0, 0, 0};
            } ip;
          } ip6_info;
        } IpGotIp6;
        struct {
          uint8_t reason = 0;
        } WiFiStaDisconnected;
      } Data;
    } ESPSystemEvent;
  } Platform;
};
struct PlatformManager {
  int AddEventHandler(void (*)(const ChipDeviceEvent *, intptr_t), intptr_t) {
    return fixture::schedule_error;
  }
  void RemoveEventHandler(void (*)(const ChipDeviceEvent *, intptr_t), intptr_t) {}
  int ScheduleWork(void (*work)(intptr_t), intptr_t) {
    if (fixture::schedule_work_error)
      return fixture::schedule_work_error;
    fixture::work = work;
    return 0;
  }
};
// A wait of the caller: the CHIP task runs what was queued meanwhile.
#define pdMS_TO_TICKS(ms) (ms)
inline void vTaskDelay(unsigned) {
  if (auto *queued = fixture::work) {
    fixture::work = nullptr;
    queued(0);
  }
}
inline PlatformManager &PlatformMgr() {
  static PlatformManager p;
  return p;
}
inline System::Layer &SystemLayer() {
  static System::Layer l;
  return l;
}
struct ConnectivityManager {
  enum { kWiFiStationMode_ApplicationControlled };
  int SetWiFiStationMode(int) { return 0; }
};
inline ConnectivityManager &ConnectivityMgr() {
  static ConnectivityManager c;
  return c;
}
struct DeviceControlServer {
  static DeviceControlServer &DeviceControlSvr() {
    static DeviceControlServer d;
    return d;
  }
};
namespace PersistedStorage {
struct Store {
  int Get(const char *k, void *out, size_t size, size_t *actual) {
    auto i = fixture::legacy.find(k);
    if (i == fixture::legacy.end())
      return CHIP_ERROR_PERSISTED_STORAGE_VALUE_NOT_FOUND;
    if (i->second.size() > size)
      return CHIP_ERROR_PERSISTED_STORAGE_FAILED;
    *actual = i->second.size();
    if (*actual)
      memcpy(out, i->second.data(), *actual);
    return 0;
  }
  int Delete(const char *k) {
    fixture::legacy.erase(k);
    return 0;
  }
};
inline Store &KeyValueStoreMgr() {
  static Store s;
  return s;
}
} // namespace PersistedStorage
namespace NetworkCommissioning {
enum class Status {
  kSuccess,
  kOtherConnectionFailure,
  kUnknownError,
  kOutOfRange,
  kBoundsExceeded,
  kNetworkIDNotFound
};
struct Network {
  uint8_t networkID[32]{};
  uint8_t networkIDLen = 0;
  bool connected = false;
};
struct NetworkIterator {
  virtual ~NetworkIterator() = default;
  virtual size_t Count() = 0;
  virtual bool Next(Network &) = 0;
  virtual void Release() = 0;
};
struct ESPScanResponseIterator {
  explicit ESPScanResponseIterator(size_t) {}
  void Release() { esp_wifi_clear_ap_list(); }
};
struct WiFiDriver {
  struct ConnectCallback {
    virtual ~ConnectCallback() = default;
    virtual void OnResult(Status, CharSpan, int32_t) = 0;
  };
  struct ScanCallback {
    virtual ~ScanCallback() = default;
    virtual void OnFinished(Status, CharSpan, ESPScanResponseIterator *) = 0;
  };
  struct NetworkStatusChangeCallback {
    virtual ~NetworkStatusChangeCallback() = default;
    virtual void OnNetworkingStatusChange(Status, Optional<ByteSpan>, Optional<int32_t>) = 0;
  };
  virtual ~WiFiDriver() = default;
  virtual NetworkIterator *GetNetworks() = 0;
  virtual uint8_t GetMaxNetworks() = 0;
  virtual uint8_t GetScanNetworkTimeoutSeconds() = 0;
  virtual uint8_t GetConnectNetworkTimeoutSeconds() = 0;
  virtual uint32_t GetSupportedWiFiBandsMask() const = 0;
  virtual int Init(NetworkStatusChangeCallback *) = 0;
  virtual void Shutdown() = 0;
  virtual Status AddOrUpdateNetwork(ByteSpan, ByteSpan, MutableCharSpan &, uint8_t &) = 0;
  virtual Status RemoveNetwork(ByteSpan, MutableCharSpan &, uint8_t &) = 0;
  virtual Status ReorderNetwork(ByteSpan, uint8_t, MutableCharSpan &) = 0;
  virtual void ConnectNetwork(ByteSpan, ConnectCallback *) = 0;
  virtual void ScanNetworks(ByteSpan, ScanCallback *) = 0;
  virtual int CommitConfiguration() = 0;
  virtual int RevertConfiguration() = 0;
};
} // namespace NetworkCommissioning
} // namespace DeviceLayer
struct PersistentStore {
  int SyncGetKeyValue(const char *, void *, uint16_t &) {
    return fixture::marker ? 0 : CHIP_ERROR_PERSISTED_STORAGE_VALUE_NOT_FOUND;
  }
};
struct FailSafe {
  bool armed = false;
  void DisarmFailSafe() { armed = false; }
  bool IsFailSafeArmed() { return fixture::failsafe; }
  bool IsFailSafeFullyDisarmed() { return !fixture::failsafe && !fixture::fail_cleanup; }
};
struct FabricTable {
  unsigned FabricCount() { return fixture::fabrics; }
};
struct Server {
  static Server &GetInstance() {
    static Server s;
    return s;
  }
  PersistentStore &GetPersistentStorage() { return store; }
  FailSafe &GetFailSafeContext() { return fail; }
  FabricTable &GetFabricTable() { return fabrics; }
  FabricTable fabrics;
  PersistentStore store;
  FailSafe fail;
};
struct DefaultStorageKeyAllocator {
  struct Key {
    const char *KeyName() { return "marker"; }
  };
  static Key FabricTableCommitMarkerKey() { return {}; }
};
namespace app {
enum class ClusterShutdownType { kPermanentRemove };
namespace Clusters {
struct BreadCrumbTracker {
  virtual ~BreadCrumbTracker() = default;
  virtual void SetBreadCrumb(uint64_t) = 0;
};
namespace GeneralCommissioning {
struct G {
  void SetBreadCrumb(uint64_t) {}
};
inline G *Instance() {
  static G g;
  return &g;
}
} // namespace GeneralCommissioning
namespace NetworkCommissioning {
constexpr uint32_t Id = 0x31;
}
struct NetworkCommissioningCluster {
  struct Context {
    BreadCrumbTracker &b;
    FailSafe &f;
    DeviceLayer::PlatformManager &p;
    DeviceLayer::DeviceControlServer &d;
  };
  NetworkCommissioningCluster() = default;
  NetworkCommissioningCluster(uint16_t, DeviceLayer::NetworkCommissioning::WiFiDriver *, Context) {}
  int Init() { return 0; }
  void Deinit() {}
};
} // namespace Clusters
template <class T> struct LazyRegisteredServerCluster {
  bool made = false;
  T cluster;
  bool IsConstructed() { return made; }
  template <class... A> void Create(A &&...) { made = true; }
  T &Cluster() { return cluster; }
  T &Registration() { return cluster; }
};
} // namespace app
} // namespace chip
namespace esp_matter {
namespace endpoint {
inline void *get(uint16_t) { return reinterpret_cast<void *>(1); }
} // namespace endpoint
namespace cluster {
inline void *get(void *, uint32_t) { return reinterpret_cast<void *>(1); }
inline int set_init_and_shutdown_callbacks(void *, void (*)(uint16_t),
                                           void (*)(uint16_t, chip::app::ClusterShutdownType)) {
  return 0;
}
} // namespace cluster
namespace data_model::provider {
struct Registry {
  template <class T> int Register(T &) { return 0; }
  template <class T> int Unregister(T *, chip::app::ClusterShutdownType) { return 0; }
};
struct Provider {
  Registry &registry() {
    static Registry r;
    return r;
  }
};
inline Provider &get_instance() {
  static Provider p;
  return p;
}
} // namespace data_model::provider
} // namespace esp_matter
