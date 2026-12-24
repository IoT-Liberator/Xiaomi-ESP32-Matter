#include "wifi_broker_platform.h"
#ifdef RVC_SOFTAP
#include "rvc_softap.h"
#ifdef RVC_SOFTAP_OWNER
#include "rvc_softap_owner.h"
#endif
#endif
#include "ble_policy.h"
#include "boot_health.h"
#include "matter_storage_guard.h"
#include "miot_product.h"
#include "stock_records.h"
#include "storage_map.h"
#include "wifi_broker.h"
#include "wifi_broker_nvs.h"
#include "xiaomi_ble_net.h"
#include "xiaomi_enrollment.h"
#include "xiaomi_identity.h"
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
#include "xiaomi_services.h"
#endif
#include "xiaomi_wifi_setup.h"
#include <atomic>
#ifdef WIFI_BROKER_PLATFORM_HOST_TEST
#include "tests/support/wifi_broker_platform.h"
#else
#include <algorithm>
#include <app/clusters/network-commissioning/NetworkCommissioningCluster.h>
#include <app/server/Server.h>
#include <clusters/general_commissioning/integration.h>
#include <cstring>
#include <esp_event.h>
#include <esp_log.h>
#include <esp_matter.h>
#include <esp_matter_data_model_provider.h>
#include <esp_netif.h>
#include <esp_random.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <lib/support/DefaultStorageKeyAllocator.h>
#include <new>
#include <nvs.h>
#include <platform/CHIPDeviceLayer.h>
#include <platform/ESP32/NetworkCommissioningDriver.h>
#include <platform/KeyValueStoreManager.h>
#endif

namespace {
using namespace chip;
using namespace chip::DeviceLayer;
namespace NC = chip::DeviceLayer::NetworkCommissioning;
namespace WB = wifi_broker;
using WB::Result;
WB::NvsStorage storage;
WB::Broker broker(storage);
WB::State staged;
bool boot_loaded = false;
std::atomic<bool> boot_ready{false};
// Xiaomi's set-up over Bluetooth LE: its status for the phone, and the request the NimBLE host
// hands over, taken by the CHIP task (`xiaomi_queued` owns the two buffers while set).
std::atomic<uint8_t> xiaomi_status{XIAOMI_BLE_NET_STATUS_IDLE};
std::atomic<bool> xiaomi_queued{false};
xiaomi_ble_net_candidate_t xiaomi_request;
std::array<uint8_t, 12> xiaomi_registration{};
// What a disconnection says about the password: the access point refused the key.
bool wrong_password(int reason) {
  return reason == WIFI_REASON_MIC_FAILURE || reason == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT ||
         reason == WIFI_REASON_AUTH_FAIL || reason == WIFI_REASON_HANDSHAKE_TIMEOUT;
}
bool legacy_cleanup_pending = false;
// A new image that is not yet confirmed while the unit may still go back to the other one
// (main/boot_health.h), read each time.
bool ota_pending() { return boot_health_may_return(); }
CHIP_ERROR cleanup_legacy() {
  if (!legacy_cleanup_pending || ota_pending())
    return CHIP_NO_ERROR;
  auto &kvs = PersistedStorage::KeyValueStoreMgr();
  for (const char *key : {"wifi-ssid", "wifi-pass"}) {
    CHIP_ERROR err = kvs.Delete(key);
    VerifyOrReturnError(err == CHIP_NO_ERROR || err == CHIP_ERROR_PERSISTED_STORAGE_VALUE_NOT_FOUND,
                        err);
    uint8_t value[64]{};
    size_t size = 0;
    err = kvs.Get(key, value, sizeof(value), &size);
    WB::Wipe(value, sizeof(value));
    VerifyOrReturnError(err == CHIP_ERROR_PERSISTED_STORAGE_VALUE_NOT_FOUND,
                        CHIP_ERROR_PERSISTED_STORAGE_FAILED);
  }
  legacy_cleanup_pending = false;
  return CHIP_NO_ERROR;
}
uint64_t millis() { return static_cast<uint64_t>(esp_timer_get_time() / 1000); }
[[noreturn]] void uncertain() {
  // Do not let an armed fail-safe process a possibly committed transaction.
  ESP_LOGE("wifi_broker", "Storage outcome uncertain; restarting");
  esp_restart();
  abort();
}
bool checked(Result r) {
  if (r == Result::StorageError || broker.Blocked())
    uncertain();
  return r == Result::Ok;
}

// The journal's SAE PWE values (main/wifi_broker.h) are fixed: 0 hunt-and-peck, 1 hash-to-element,
// 2 both. ESP-IDF 6 numbers its enumeration from "unspecified", so the two are mapped, never cast:
// a unit that never stored a policy reports WPA3_SAE_PWE_BOTH, and a cast made that a value the
// journal refuses, which refused the whole start.
bool pwe_from_idf(wifi_sae_pwe_method_t pwe, uint8_t &out) {
  switch (pwe) {
  case WPA3_SAE_PWE_HUNT_AND_PECK:
    out = 0;
    return true;
  case WPA3_SAE_PWE_HASH_TO_ELEMENT:
    out = 1;
    return true;
  case WPA3_SAE_PWE_UNSPECIFIED: // The driver's default, which is both.
  case WPA3_SAE_PWE_BOTH:
    out = 2;
    return true;
  default:
    return false;
  }
}
wifi_sae_pwe_method_t pwe_to_idf(uint8_t pwe) {
  return pwe == 0   ? WPA3_SAE_PWE_HUNT_AND_PECK
         : pwe == 1 ? WPA3_SAE_PWE_HASH_TO_ELEMENT
                    : WPA3_SAE_PWE_BOTH;
}
bool wifi_from_idf(const wifi_config_t &c, WB::Wifi &w) {
  const auto &s = c.sta;
  // Explicitly exclude policy this schema cannot round-trip. Classic ESP32 only.
  if (s.rm_enabled || s.btm_enabled || s.mbo_enabled || s.ft_enabled || s.owe_enabled ||
      s.transition_disable || s.reserved1 || s.sae_pk_mode || s.he_dcm_set ||
      s.he_dcm_max_constellation_tx || s.he_dcm_max_constellation_rx || s.he_mcs9_enabled ||
      s.he_su_beamformee_disabled || s.he_trig_su_bmforming_feedback_disabled ||
      s.he_trig_mu_bmforming_partial_feedback_disabled || s.he_trig_cqi_feedback_disabled ||
      s.vht_su_beamformee_disabled || s.vht_mu_beamformee_disabled || s.vht_mcs8_enabled ||
      s.reserved2 || s.scan_method > WIFI_ALL_CHANNEL_SCAN ||
      s.sort_method > WIFI_CONNECT_AP_BY_SECURITY ||
      std::any_of(std::begin(s.sae_h2e_identifier), std::end(s.sae_h2e_identifier),
                  [](uint8_t v) { return v != 0; }))
    return false;
  uint8_t pwe = 0;
  if (!pwe_from_idf(s.sae_pwe_h2e, pwe))
    return false;
  w = WB::Wifi{};
  w.ssid_size = strnlen(reinterpret_cast<const char *>(s.ssid), 32);
  w.password_size = strnlen(reinterpret_cast<const char *>(s.password), 64);
  memcpy(w.ssid.data(), s.ssid, w.ssid_size);
  memcpy(w.password.data(), s.password, w.password_size);
  w.channel = s.channel;
  w.bssid_set = s.bssid_set;
  if (w.bssid_set)
    memcpy(w.bssid.data(), s.bssid, 6);
  w.all_channel_scan = s.scan_method == WIFI_ALL_CHANNEL_SCAN;
  w.sort_by_signal = s.sort_method == WIFI_CONNECT_AP_BY_SIGNAL;
  w.minimum_rssi = s.threshold.rssi;
  w.minimum_auth = s.threshold.authmode;
  w.pmf_capable = s.pmf_cfg.capable;
  w.pmf_required = s.pmf_cfg.required;
  w.sae_pwe = pwe;
  w.failure_retries = s.failure_retry_cnt;
  w.listen_interval = s.listen_interval;
  return true;
}

// What the driver keeps of a station policy (ESP-IDF 6, `wifi_scan_threshold_t`): an RSSI floor of
// 0 or more becomes -127; an "open" floor with a WPA2-length password becomes WPA2-PSK, and a mixed
// floor becomes its stronger half. The journal keeps what was asked; the readback is compared with
// either.
WB::Wifi driver_kept(WB::Wifi w) {
  if (w.minimum_rssi >= 0)
    w.minimum_rssi = -127;
  if (w.minimum_auth == WIFI_AUTH_OPEN && w.password_size >= 8)
    w.minimum_auth = WIFI_AUTH_WPA2_PSK;
  else if (w.minimum_auth == WIFI_AUTH_WPA_WPA2_PSK)
    w.minimum_auth = WIFI_AUTH_WPA2_PSK;
  else if (w.minimum_auth == WIFI_AUTH_WPA2_WPA3_PSK)
    w.minimum_auth = WIFI_AUTH_WPA3_PSK;
  // A listen interval of 0 is kept as the driver's default, 3: the state a factory reset leaves
  // (no network, every setting at its default) reads back so.
  if (w.listen_interval == 0)
    w.listen_interval = 3;
  // Deprecated in ESP-IDF 6 and always read back as set. The original 4 Pro firmware stores 0.
  w.pmf_capable = true;
  return w;
}
bool apply(const WB::State &state) {
  if (const char *diagnostic = WB::RegionMismatch(state)) {
    ESP_LOGE("wifi_broker", "%s", diagnostic);
    return false;
  }
  // The radio country of the state: set when the driver has another one (at start-up, and when
  // a change of region is applied), and read back.
  char country[3] = {static_cast<char>(state.radio_country[0]),
                     static_cast<char>(state.radio_country[1]), 0};
  char applied[3]{};
  if (esp_wifi_get_country_code(applied) != ESP_OK)
    return false;
  if (memcmp(applied, country, 2) &&
      (esp_wifi_set_country_code(country, false) != ESP_OK ||
       esp_wifi_get_country_code(applied) != ESP_OK || memcmp(applied, country, 2)))
    return false;
  wifi_config_t config{};
  const auto &w = state.wifi;
  memcpy(config.sta.ssid, w.ssid.data(), w.ssid_size);
  memcpy(config.sta.password, w.password.data(), w.password_size);
  config.sta.channel = w.channel;
  config.sta.bssid_set = w.bssid_set;
  memcpy(config.sta.bssid, w.bssid.data(), 6);
  config.sta.scan_method = w.all_channel_scan ? WIFI_ALL_CHANNEL_SCAN : WIFI_FAST_SCAN;
  config.sta.sort_method =
      w.sort_by_signal ? WIFI_CONNECT_AP_BY_SIGNAL : WIFI_CONNECT_AP_BY_SECURITY;
  config.sta.threshold.rssi = w.minimum_rssi;
  config.sta.threshold.authmode = static_cast<wifi_auth_mode_t>(w.minimum_auth);
  config.sta.pmf_cfg.capable = w.pmf_capable;
  config.sta.pmf_cfg.required = w.pmf_required;
  config.sta.sae_pwe_h2e = pwe_to_idf(w.sae_pwe);
  config.sta.failure_retry_cnt = w.failure_retries;
  config.sta.listen_interval = w.listen_interval;
  bool ok = esp_wifi_set_storage(WIFI_STORAGE_RAM) == ESP_OK &&
            esp_wifi_set_config(WIFI_IF_STA, &config) == ESP_OK;
  WB::Wipe(&config, sizeof(config));
  WB::State readback = state;
  ok = ok && esp_wifi_get_config(WIFI_IF_STA, &config) == ESP_OK &&
       wifi_from_idf(config, readback.wifi);
  WB::State kept = state;
  kept.wifi = driver_kept(state.wifi);
  ok = ok && (WB::Equal(state, readback) || WB::Equal(kept, readback));
  WB::Wipe(&config, sizeof(config));
  WB::Wipe(&readback, sizeof(readback));
  WB::Wipe(&kept, sizeof(kept));
  return ok;
}

bool load_factory(WB::Enrollment &e) {
  nvs_handle_t h;
  esp_err_t error =
      nvs_open_from_partition(storage_map_nvs_label(STORAGE_XIAOMI), "xiaomi", NVS_READONLY, &h);
  if (error == ESP_ERR_NVS_NOT_FOUND)
    return true; // Matter-only device.
  if (error != ESP_OK)
    return false;
  size_t length = e.lan_token.size();
  error = nvs_get_blob(h, "lan_token", e.lan_token.data(), &length);
  bool ok = error == ESP_ERR_NVS_NOT_FOUND || (error == ESP_OK && length == 16);
  e.lan_token_present = error == ESP_OK;
  error = nvs_get_u64(h, "account_uid", &e.account_uid);
  ok = ok && (error == ESP_OK || error == ESP_ERR_NVS_NOT_FOUND);
  uint8_t enabled = 0;
  error = nvs_get_u8(h, "cloud_enabled", &enabled);
  ok = ok && (error == ESP_ERR_NVS_NOT_FOUND || (error == ESP_OK && enabled <= 1));
  e.cloud_enabled = enabled == 1;
  // Optional: the two characters of the Cloud region, first character in the low byte. A record
  // without it is a unit of the default region. A region this image has no host for leaves the
  // Cloud client off and everything else as it is.
  uint16_t region = 0;
  error = nvs_get_u16(h, "region", &region);
  ok = ok && (error == ESP_OK || error == ESP_ERR_NVS_NOT_FOUND);
  if (error == ESP_OK) {
    deployment_region::Code code{{static_cast<uint8_t>(region), static_cast<uint8_t>(region >> 8)}};
    if (deployment_region::Find(code)) {
      e.cloud_region = code;
    } else {
      e.cloud_enabled = false;
      ESP_LOGE("wifi_broker", "%s", deployment_region::Unknown);
    }
  }
  nvs_close(h);
  return ok;
}

// The stock firmware's settings, for a unit that ran it before this firmware (docs/STORAGE_MAP.md,
// "What `minvs` holds"): read once, when the journal does not exist yet and no
// enrollment record was provisioned. `minvs` is only read. What the stock records hold that this
// firmware cannot use is left out; a whole that is not a valid state is not imported at all.
bool read_stock(void *, uint32_t offset, void *data, size_t size) {
  return storage_map_stock_records_read(offset, data, size) == ESP_OK;
}
// The enrollment record of an imported unit, from this chip's own identity: what LAN and the Cloud
// need beside the journal, and what a start without a journal imports again. Written before the
// journal, so that a cut in between imports the same state at the next start.
bool write_record(const WB::Enrollment &e, [[maybe_unused]] bool generated = false) {
  uint64_t did = 0;
  uint8_t mac[6];
  nvs_handle_t h;
  if (!xiaomi_identity_did(&did) || !xiaomi_identity_mac(mac) ||
      nvs_open_from_partition(storage_map_nvs_label(STORAGE_XIAOMI), "xiaomi", NVS_READWRITE, &h) !=
          ESP_OK)
    return false;
  bool ok = nvs_set_u64(h, "did", did) == ESP_OK && nvs_set_blob(h, "mac", mac, 6) == ESP_OK;
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
  // A new local credential may reach storage before the Matter response reaches the client.
  // Mark it before writing it so recovery never mistakes a partial write for an imported token.
  if (generated)
    ok = ok && nvs_set_u8(h, "lan_private", 1) == ESP_OK;
#endif
  ok = ok && nvs_set_blob(h, "lan_token", e.lan_token.data(), e.lan_token.size()) == ESP_OK &&
       nvs_set_u64(h, "account_uid", e.account_uid) == ESP_OK &&
       nvs_set_u8(h, "cloud_enabled", e.cloud_enabled) == ESP_OK &&
       nvs_set_u16(h, "region", e.cloud_region[0] | e.cloud_region[1] << 8) == ESP_OK &&
       nvs_commit(h) == ESP_OK;
  nvs_close(h);
  return ok;
}

// The journal and Xiaomi record hold the same primary credential. The record may be one write
// ahead if power failed after its commit but before the journal commit. On a retry, reuse that
// credential instead of drawing another one. Neither a malformed record nor an identity for a
// different unit can be silently replaced.
bool read_record_token(std::array<uint8_t, 16> &token, bool &present, bool &identity_complete) {
  token.fill(0);
  present = identity_complete = false;
  uint64_t expected_did = 0;
  uint8_t expected_mac[6]{};
  if (!xiaomi_identity_did(&expected_did) || !xiaomi_identity_mac(expected_mac))
    return false;
  nvs_handle_t h;
  esp_err_t error =
      nvs_open_from_partition(storage_map_nvs_label(STORAGE_XIAOMI), "xiaomi", NVS_READONLY, &h);
  if (error == ESP_ERR_NVS_NOT_FOUND)
    return true;
  if (error != ESP_OK)
    return false;
  size_t length = token.size();
  error = nvs_get_blob(h, "lan_token", token.data(), &length);
  bool ok = error == ESP_ERR_NVS_NOT_FOUND ||
            (error == ESP_OK && length == token.size() && WB::UsableToken(token));
  present = error == ESP_OK && ok;
  if (!present)
    token.fill(0);
  uint64_t did = 0;
  error = nvs_get_u64(h, "did", &did);
  bool did_present = error == ESP_OK;
  ok = ok && (error == ESP_ERR_NVS_NOT_FOUND || (did_present && did == expected_did));
  uint8_t mac[6]{};
  length = sizeof(mac);
  error = nvs_get_blob(h, "mac", mac, &length);
  bool mac_present = error == ESP_OK;
  ok = ok && (error == ESP_ERR_NVS_NOT_FOUND ||
              (mac_present && length == sizeof(mac) && !memcmp(mac, expected_mac, sizeof(mac))));
  identity_complete = did_present && mac_present;
  WB::Wipe(mac, sizeof(mac));
  nvs_close(h);
  if (!ok) {
    token.fill(0);
    present = identity_complete = false;
  }
  return ok;
}
void load_stock(WB::State &state) {
  if (state.enrollment.lan_token_present || state.enrollment.account_uid)
    return; // A provisioned enrollment record wins.
  stock_records_t stock;
  if (!stock_records_parse(read_stock, nullptr, STOCK_RECORDS_BYTES, MIOT_PRODUCT_MODEL, &stock) ||
      !stock.model) {
    WB::Wipe(&stock, sizeof(stock));
    return; // Not a unit of this model that ran the stock firmware.
  }
  WB::State next = state;
  auto &e = next.enrollment;
  memcpy(e.lan_token.data(), stock.token, e.lan_token.size());
  e.lan_token_present = stock.token_present && WB::UsableToken(e.lan_token);
  if (!e.lan_token_present)
    e.lan_token.fill(0);
  if (stock.registration_present) {
    memcpy(e.ble_registration.data(), stock.registration, e.ble_registration.size());
    e.ble_registration_present = true;
  }
  e.gmt_offset_seconds = stock.gmt_present ? stock.gmt_offset : 0;
  deployment_region::Code code{
      {static_cast<uint8_t>(stock.region[0]), static_cast<uint8_t>(stock.region[1])}};
  const auto *region = stock.region[0] ? deployment_region::Find(code) : nullptr;
  if (region) {
    e.cloud_region = code;
    next.radio_country = region->radio;
  }
  // The account comes with the Cloud only where the stock unit used it: a region this image
  // serves, and the token the Cloud knows the unit by.
  e.account_uid = stock.account;
  e.cloud_enabled = stock.account && region && e.lan_token_present;
  if (!next.wifi.ssid_size && stock.ssid_size) {
    memcpy(next.wifi.ssid.data(), stock.ssid, stock.ssid_size);
    memcpy(next.wifi.password.data(), stock.password, stock.password_size);
    next.wifi.ssid_size = stock.ssid_size;
    next.wifi.password_size = stock.password_size;
    if (!WB::Valid(next))
      next.wifi = state.wifi;
  }
  // Without the record, LAN and the Cloud cannot use the enrollment: only the network is taken.
  if (!WB::Valid(next) || !e.lan_token_present || !write_record(e)) {
    ESP_LOGE("wifi_broker", "Stock enrollment not imported");
    WB::Wifi wifi = next.wifi;
    next = state;
    next.wifi = wifi;
  }
  if (WB::Valid(next))
    state = next;
  WB::Wipe(&next, sizeof(next));
  WB::Wipe(&stock, sizeof(stock));
}

#if !(defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1)
// The original settings forget the account as their own firmware deletes a value (main/
// stock_records.h), so that neither firmware binds the unit again after its owner let it go.
bool release_stock_account() {
  uint8_t first;
  if (!read_stock(nullptr, 0, &first, 1))
    return true; // No such partition, and nothing that could be taken from it.
  return stock_records_forget(read_stock, storage_map_stock_record_retire, nullptr,
                              STOCK_RECORDS_BYTES, "ot_config.uid");
}
// A factory reset by a version that left the account in `minvs`: the enrollment record has a
// token, and the reset removed its account key.
bool reset_before() {
  nvs_handle_t h;
  uint64_t account;
  size_t length = 0;
  if (nvs_open_from_partition(storage_map_nvs_label(STORAGE_XIAOMI), "xiaomi", NVS_READONLY, &h) !=
      ESP_OK)
    return false;
  bool token = nvs_get_blob(h, "lan_token", nullptr, &length) == ESP_OK;
  bool key = nvs_get_u64(h, "account_uid", &account) == ESP_OK;
  nvs_close(h);
  return token && !key;
}
// The original firmware has an account and the journal has none: taken, with its region and time
// offset. The LAN token says nothing here: Matter can have given one, and the unit keeps its own.
// Without one the original token comes along. Called when the journal is steady, before the
// enrollment is published.
void adopt_stock_account() {
  if (staged.enrollment.account_uid || (reset_before() && !boot_health_from_stock()))
    return;
  stock_records_t stock;
  if (stock_records_parse(read_stock, nullptr, STOCK_RECORDS_BYTES, MIOT_PRODUCT_MODEL, &stock) &&
      stock.model && stock.account && stock.region[0]) {
    const auto *region = deployment_region::Find(
        {{static_cast<uint8_t>(stock.region[0]), static_cast<uint8_t>(stock.region[1])}});
    WB::Enrollment next = staged.enrollment;
    next.account_uid = stock.account;
    next.cloud_enabled = true;
    bool ok = region != nullptr;
    if (ok && !next.lan_token_present) {
      next.cloud_region = region->cloud;
      memcpy(next.lan_token.data(), stock.token, next.lan_token.size());
      next.lan_token_present = stock.token_present;
      ok = stock.token_present && WB::UsableToken(next.lan_token) && write_record(next) &&
           broker.ProvisionLanToken(next.lan_token) == Result::Ok;
    }
    if (ok && broker.SetAccount(stock.account, *region, stock.gmt_present ? stock.gmt_offset : 0) ==
                  Result::Ok) {
      staged = *broker.CommittedState();
      ESP_LOGE("wifi_broker", "Account taken from the original settings");
    }
    WB::Wipe(&next, sizeof(next));
  }
  WB::Wipe(&stock, sizeof(stock));
}
#endif

// A factory reset gives the unit a new LAN token, and the enrollment record in the device records
// is brought in line first: it is what a start without a journal imports, so neither the old token
// nor the old owner's account can come back from it. Returns false when the record could not be
// written and read back; the journal is then not touched. A unit without the record has nothing
// there to update.
bool renew_record(const WB::Enrollment &e) {
  nvs_handle_t h;
  esp_err_t error =
      nvs_open_from_partition(storage_map_nvs_label(STORAGE_XIAOMI), "xiaomi", NVS_READONLY, &h);
  if (error == ESP_ERR_NVS_NOT_FOUND)
    return true;
  if (error != ESP_OK)
    return false;
  nvs_close(h);
  if (nvs_open_from_partition(storage_map_nvs_label(STORAGE_XIAOMI), "xiaomi", NVS_READWRITE, &h) !=
      ESP_OK)
    return false;
  bool ok = nvs_set_blob(h, "lan_token", e.lan_token.data(), e.lan_token.size()) == ESP_OK;
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
  // The replacement token after a reset is initially known only to the device.
  ok = ok && nvs_set_u8(h, "lan_private", 1) == ESP_OK;
#endif
  for (const char *key : {"account_uid", "cloud_enabled"}) {
    error = nvs_erase_key(h, key);
    ok = ok && (error == ESP_OK || error == ESP_ERR_NVS_NOT_FOUND);
  }
  ok = ok && nvs_commit(h) == ESP_OK;
  std::array<uint8_t, 16> stored{};
  size_t length = stored.size();
  ok = ok && nvs_get_blob(h, "lan_token", stored.data(), &length) == ESP_OK &&
       length == stored.size() && stored == e.lan_token;
  WB::Wipe(stored.data(), stored.size());
  nvs_close(h);
  return ok;
}

bool marker_absent() {
  auto *p = &Server::GetInstance().GetPersistentStorage();
  uint8_t buffer[64];
  uint16_t length = sizeof(buffer);
  auto error = p->SyncGetKeyValue(
      DefaultStorageKeyAllocator::FabricTableCommitMarkerKey().KeyName(), buffer, length);
  if (error == CHIP_ERROR_PERSISTED_STORAGE_VALUE_NOT_FOUND)
    return true;
  if (error != CHIP_NO_ERROR)
    uncertain();
  return false;
}

#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
// Legacy and imported LAN credentials remain independent ways in. A reset
// interrupted between the device record and journal must not reclassify them.
bool private_lan_token(const WB::Enrollment &e) {
  nvs_handle_t h;
  if (!e.lan_token_present || nvs_open_from_partition(storage_map_nvs_label(STORAGE_XIAOMI),
                                                      "xiaomi", NVS_READONLY, &h) != ESP_OK)
    return false;
  uint8_t flag = 0;
  decltype(e.lan_token) stored{};
  size_t length = stored.size();
  bool match = nvs_get_u8(h, "lan_private", &flag) == ESP_OK && flag == 1 &&
               nvs_get_blob(h, "lan_token", stored.data(), &length) == ESP_OK &&
               length == stored.size() && stored == e.lan_token;
  WB::Wipe(stored.data(), stored.size());
  nvs_close(h);
  return match;
}

// A failed hint update must not turn a healthy enrollment into a boot loop.
// Live proof of ownership always wins for the current boot.
void mark_lan_provisioned() {
  nvs_handle_t h;
  if (nvs_open_from_partition(storage_map_nvs_label(STORAGE_XIAOMI), "xiaomi", NVS_READWRITE, &h) ==
      ESP_OK) {
    const auto status = nvs_erase_key(h, "lan_private");
    const bool ok =
        status == ESP_ERR_NVS_NOT_FOUND || (status == ESP_OK && nvs_commit(h) == ESP_OK);
    nvs_close(h);
    if (ok)
      return;
  }
  ESP_LOGW("wifi_broker", "Could not persist LAN enrollment confirmation");
}
#endif

class Driver final : public NC::WiFiDriver {
  enum class Stage { Boot, Idle, Stop, Start, Connecting, Ready, Failed, Restart };
  Stage stage_ = Stage::Boot;
  bool restore_ = false, initialized_ = false, commit_materialize_ = false;
  bool ip4_ = false, ip6_ = false, associated_ = false;
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
  bool had_fabric_ = false, last_removed_ = false, lan_private_ = false;
  bool restart_queued_ = false;

  void CheckLastFabric() {
    if (lan_private_ && xiaomi_lan_answered()) {
      mark_lan_provisioned();
      lan_private_ = false;
    }
    const auto *state = broker.CommittedState();
    if (!last_removed_ || !state)
      return;
    const auto &e = state->enrollment;
    if (!state->wifi.ssid_size || e.account_uid || e.cloud_enabled || e.ble_registration_present ||
        (e.lan_token_present && !lan_private_)) {
      last_removed_ = false;
      return;
    }
    auto &server = Server::GetInstance();
    if (stage_ != Stage::Idle || scan_ || connect_ || ota_pending() || legacy_cleanup_pending ||
        server.GetFabricTable().FabricCount() ||
        !server.GetFailSafeContext().IsFailSafeFullyDisarmed() || !xiaomi_enrollment().Pause())
      return;
    // A LAN operation may have finished while we acquired the pause.
    if (lan_private_ && xiaomi_lan_answered()) {
      last_removed_ = false;
      Publish();
      return;
    }
    if (!checked(broker.ForgetNetwork()))
      uncertain();
    // Keep the live link up until the queued restart so RemoveFabric can answer.
    last_removed_ = false;
    stage_ = Stage::Restart;
  }
#endif
  // Whose transaction the stages below carry out: Matter's, or Xiaomi's set-up.
  WB::Owner owner_ = WB::Owner::Matter;
#ifdef RVC_SOFTAP
  bool softap_pending_ = false;
#ifdef RVC_SOFTAP_OWNER
  bool radio_only_ = false;
#endif
#endif
  uint64_t deadline_ = 0, scan_deadline_ = 0, generation_ = 0, remove_at_ = 0;
  ConnectCallback *connect_ = nullptr;
  ScanCallback *scan_ = nullptr;
  NetworkStatusChangeCallback *status_ = nullptr;
  uint8_t scan_ssid_[33]{};

  static void timer(System::Layer *, void *p) { static_cast<Driver *>(p)->Tick(); }
  static void event(const ChipDeviceEvent *e, intptr_t p) {
    reinterpret_cast<Driver *>(p)->Event(e);
  }
  void Complete(NC::Status result, int32_t reason = 0) {
    auto *callback = connect_;
    connect_ = nullptr; // Reentrant callbacks never see the previous slot.
    if (callback)
      callback->OnResult(result, CharSpan(), reason);
  }
  void Changed(bool connected, int32_t reason = 0) {
    if (status_)
      status_->OnNetworkingStatusChange(
          connected ? NC::Status::kSuccess : NC::Status::kOtherConnectionFailure,
          MakeOptional(ByteSpan(staged.wifi.ssid.data(), staged.wifi.ssid_size)),
          MakeOptional(reason));
  }
  bool Match(ByteSpan ssid) {
    return staged.wifi.ssid_size != 0 && ssid.size() == staged.wifi.ssid_size &&
           memcmp(ssid.data(), staged.wifi.ssid.data(), ssid.size()) == 0;
  }

public:
  void Publish() {
    const auto *state = broker.CommittedState();
    if (!state || !xiaomi_enrollment().Publish(state->enrollment))
      uncertain();
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
    const auto &e = state->enrollment;
    lan_private_ = private_lan_token(e);
    if (lan_private_ &&
        (e.account_uid || e.cloud_enabled || e.ble_registration_present || xiaomi_lan_answered())) {
      mark_lan_provisioned();
      lan_private_ = false;
    }
#endif
#ifdef RVC_SOFTAP_OWNER
    if (state->wifi.ssid_size || state->enrollment.account_uid ||
        state->enrollment.ble_registration_present)
      rvc_softap::owner::Clear();
#endif
  }

private:
  void StartApplied() {
    if (!apply(staged))
      uncertain();
    if (commit_materialize_) {
      if (!checked(broker.FinishCommit(WB::Owner::Matter, generation_, staged)))
        uncertain();
      Publish();
      commit_materialize_ = false;
      restore_ = true;
    } else if (restore_) {
      if (!marker_absent())
        return; // Deferred boot fabric cleanup still owns the receipt.
      if (!checked(broker.FinishRecovery(generation_, staged)))
        uncertain();
#if !(defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1)
      adopt_stock_account();
#endif
      Publish();
    } else if (!checked(broker.Applied(owner_, generation_, staged))) {
      uncertain();
    }
    StartRadio();
  }
  void StartRadio() {
#ifdef RVC_SOFTAP
    bool empty = restore_ && !staged.wifi.ssid_size && !staged.enrollment.account_uid &&
                 !staged.enrollment.ble_registration_present && !ota_pending() &&
                 Server::GetInstance().GetFabricTable().FabricCount() == 0;
#ifdef RVC_SOFTAP_OWNER
    if (empty) {
      const bool eligible = CanStartXiaomi();
      rvc_softap::owner::Update(eligible);
      empty = eligible && rvc_softap::owner::Active();
    }
#endif
    if (!rvc_softap::Configure(empty))
      uncertain();
#endif
    stage_ = Stage::Start;
    if (esp_wifi_start() != ESP_OK)
      uncertain();
  }
  void Stop(bool restore) {
#ifdef RVC_SOFTAP_OWNER
    radio_only_ = false;
#endif
#ifdef RVC_SOFTAP
    rvc_softap::Deactivate();
#endif
    bool already_stopping = stage_ == Stage::Stop;
    restore_ = restore;
    ip4_ = ip6_ = associated_ = false;
    generation_ = broker.Generation();
    stage_ = Stage::Stop;
    deadline_ = millis() + 35000;
    if (already_stopping)
      return; // Existing queued stop acknowledgement is the barrier for both requests.
    auto error = esp_wifi_stop();
    if (error != ESP_OK)
      uncertain();
  }
  NC::Status StageCandidate(const WB::State &next, WB::Owner owner = WB::Owner::Matter) {
    if (stage_ != Stage::Idle && stage_ != Stage::Ready && stage_ != Stage::Failed)
      return NC::Status::kUnknownError;
    if (scan_ || broker.CurrentOwner() == WB::Owner::Xiaomi || !xiaomi_enrollment().Pause())
      return NC::Status::kUnknownError;
    uint64_t generation;
    auto result = broker.CurrentOwner() == WB::Owner::Matter
                      ? broker.ReplaceCandidate(next, generation)
                      : broker.Prepare(owner, next, owner == WB::Owner::Xiaomi, generation);
    if (!checked(result)) {
      if (broker.CommittedState())
        Publish();
      return NC::Status::kUnknownError;
    }
    staged = next;
    generation_ = generation;
    owner_ = owner;
    return NC::Status::kSuccess;
  }
  // Xiaomi's set-up ends without a network: back to what was committed before it.
  void XiaomiFail(xiaomi_ble_net_status_t status) {
    xiaomi_status.store(status);
    if (!checked(broker.BeginRollback(WB::Owner::Xiaomi, broker.Generation())))
      uncertain();
    staged = *broker.RecoveryTarget();
#ifdef RVC_SOFTAP
    if (softap_pending_) {
      softap_pending_ = false;
      rvc_softap::Report(rvc_softap::Outcome::RolledBack);
    }
#endif
    owner_ = WB::Owner::Matter;
    Stop(true);
  }

  bool CanStartXiaomi() const {
    return !connect_ && !scan_ && !ota_pending() && !legacy_cleanup_pending &&
           !staged.wifi.ssid_size && broker.CurrentOwner() == WB::Owner::None &&
           Server::GetInstance().GetFabricTable().FabricCount() == 0 &&
           !Server::GetInstance().GetFailSafeContext().IsFailSafeArmed();
  }
  enum class SetupSource { BLE, SoftAP };
  bool BeginXiaomi(const WB::State &next, SetupSource source) {
    if (StageCandidate(next, WB::Owner::Xiaomi) != NC::Status::kSuccess)
      return false;
    if (source == SetupSource::BLE)
      xiaomi_status.store(XIAOMI_BLE_NET_STATUS_STARTED);
#ifdef RVC_SOFTAP
    else {
      softap_pending_ = true;
      rvc_softap::Report(rvc_softap::Outcome::Staged); // Stop closes the AP.
    }
#endif
    Stop(false);
    return true;
  }
#ifdef RVC_SOFTAP
  void SoftAPOffer() {
    rvc_softap::Offer offer{};
    if (rvc_softap::Take(offer)) {
      WB::State next = staged;
      if (stage_ != Stage::Idle || !CanStartXiaomi() || !rvc_softap::Apply(offer, next) ||
          !BeginXiaomi(next, SetupSource::SoftAP))
        rvc_softap::Report(rvc_softap::Outcome::Refused);
      WB::Wipe(&next, sizeof(next));
    }
    WB::Wipe(&offer, sizeof(offer));
  }
#endif

public:
  class Networks final : public NC::NetworkIterator {
    NC::Network entry_{};
    bool present_, used_ = false;

  public:
    Networks() : present_(staged.wifi.ssid_size != 0) {
      entry_.networkIDLen = staged.wifi.ssid_size;
      memcpy(entry_.networkID, staged.wifi.ssid.data(), entry_.networkIDLen);
      wifi_ap_record_t ap{};
      entry_.connected = present_ && esp_wifi_sta_get_ap_info(&ap) == ESP_OK &&
                         memcmp(ap.ssid, entry_.networkID, entry_.networkIDLen) == 0 &&
                         strnlen(reinterpret_cast<char *>(ap.ssid), 32) == entry_.networkIDLen;
    }
    size_t Count() override { return present_ ? 1 : 0; }
    bool Next(NC::Network &out) override {
      if (!present_ || used_)
        return false;
      used_ = true;
      out = entry_;
      return true;
    }
    void Release() override { delete this; }
  };
  NC::NetworkIterator *GetNetworks() override { return new (std::nothrow) Networks; }
  uint8_t GetMaxNetworks() override { return 1; }
  uint8_t GetScanNetworkTimeoutSeconds() override { return 10; }
  uint8_t GetConnectNetworkTimeoutSeconds() override { return 35; }
  uint32_t GetSupportedWiFiBandsMask() const override { return 1; }
  CHIP_ERROR Init(NetworkStatusChangeCallback *callback) override {
    VerifyOrReturnError(boot_loaded && !initialized_, CHIP_ERROR_INCORRECT_STATE);
    status_ = callback;
    ReturnErrorOnFailure(PlatformMgr().AddEventHandler(event, reinterpret_cast<intptr_t>(this)));
    initialized_ = true;
    generation_ = broker.Generation();
    deadline_ = millis() + 35000;
    Tick();
    return CHIP_NO_ERROR;
  }
  void Shutdown() override {
#ifdef RVC_SOFTAP_OWNER
    rvc_softap::owner::Clear();
    radio_only_ = false;
#endif
#ifdef RVC_SOFTAP
    rvc_softap::Deactivate();
#endif
    boot_ready.store(false);
    SystemLayer().CancelTimer(timer, this);
    PlatformMgr().RemoveEventHandler(event, reinterpret_cast<intptr_t>(this));
    status_ = nullptr;
    Complete(NC::Status::kUnknownError);
    if (scan_) {
      auto *cb = scan_;
      scan_ = nullptr;
      esp_wifi_scan_stop();
      esp_wifi_clear_ap_list();
      cb->OnFinished(NC::Status::kUnknownError, CharSpan(), nullptr);
    }
    initialized_ = false;
  }
  NC::Status AddOrUpdateNetwork(ByteSpan ssid, ByteSpan password, MutableCharSpan &debug,
                                uint8_t &index) override {
    debug.reduce_size(0);
    index = 0;
    if (ssid.empty() || ssid.size() > 32 || password.size() > 64 ||
        memchr(ssid.data(), 0, ssid.size()))
      return NC::Status::kOutOfRange;
    if (staged.wifi.ssid_size && !Match(ssid))
      return NC::Status::kBoundsExceeded;
    WB::State next = staged;
    next.wifi.ssid.fill(0);
    next.wifi.password.fill(0);
    next.wifi.ssid_size = ssid.size();
    next.wifi.password_size = password.size();
    memcpy(next.wifi.ssid.data(), ssid.data(), ssid.size());
    if (!password.empty())
      memcpy(next.wifi.password.data(), password.data(), password.size());
    auto result = WB::Valid(next) ? StageCandidate(next) : NC::Status::kOutOfRange;
    WB::Wipe(&next, sizeof(next));
    return result;
  }
  NC::Status RemoveNetwork(ByteSpan ssid, MutableCharSpan &debug, uint8_t &index) override {
    debug.reduce_size(0);
    index = 0;
    if (!Match(ssid))
      return NC::Status::kNetworkIDNotFound;
    WB::State next = staged;
    next.wifi = WB::Wifi{};
    auto result = StageCandidate(next);
    WB::Wipe(&next, sizeof(next));
    // Removal remains staged so existing CASE can complete over the current link.
    return result;
  }
  NC::Status ReorderNetwork(ByteSpan ssid, uint8_t index, MutableCharSpan &debug) override {
    debug.reduce_size(0);
    return index         ? NC::Status::kOutOfRange
           : Match(ssid) ? NC::Status::kSuccess
                         : NC::Status::kNetworkIDNotFound;
  }
  void ConnectNetwork(ByteSpan ssid, ConnectCallback *callback) override {
    if (connect_ || scan_ || !Match(ssid) ||
        (stage_ != Stage::Idle && stage_ != Stage::Ready && stage_ != Stage::Failed)) {
      callback->OnResult(NC::Status::kUnknownError, CharSpan(), 0);
      return;
    }
    if (broker.CurrentOwner() == WB::Owner::Xiaomi ||
        (broker.CurrentOwner() == WB::Owner::None &&
         StageCandidate(staged) != NC::Status::kSuccess)) {
      callback->OnResult(NC::Status::kUnknownError, CharSpan(), 0);
      return;
    }
    connect_ = callback;
    if (!checked(broker.ReplaceCandidate(staged, generation_))) {
      Complete(NC::Status::kUnknownError);
      return;
    }
    Stop(false);
  }
  void ScanNetworks(ByteSpan ssid, ScanCallback *callback) override {
    if (scan_ || connect_ || broker.CurrentOwner() == WB::Owner::Xiaomi || stage_ == Stage::Boot ||
        stage_ == Stage::Stop || stage_ == Stage::Start || ssid.size() > 32) {
      callback->OnFinished(NC::Status::kUnknownError, CharSpan(), nullptr);
      return;
    }
    memset(scan_ssid_, 0, sizeof(scan_ssid_));
    if (!ssid.empty())
      memcpy(scan_ssid_, ssid.data(), ssid.size());
    wifi_scan_config_t config{};
    config.ssid = ssid.empty() ? nullptr : scan_ssid_;
    config.show_hidden = true;
    scan_ = callback;
    scan_deadline_ = millis() + 10000;
    if (esp_wifi_scan_start(&config, false) != ESP_OK)
      ScanDone(false);
  }
  void ScanDone(bool ok) {
    auto *cb = scan_;
    scan_ = nullptr;
    if (!cb)
      return;
    uint16_t count = 0;
    ok = ok && esp_wifi_scan_get_ap_num(&count) == ESP_OK;
    NC::ESPScanResponseIterator iterator(std::min<uint16_t>(count, 32));
    cb->OnFinished(ok ? NC::Status::kSuccess : NC::Status::kUnknownError, CharSpan(),
                   ok ? &iterator : nullptr);
    iterator.Release();
  }
  CHIP_ERROR CommitConfiguration() override {
    // General Commissioning has already checked/committed. Unrelated events cannot commit Xiaomi.
    return broker.CommittedState() ? CHIP_NO_ERROR : CHIP_ERROR_INCORRECT_STATE;
  }
  CHIP_ERROR RevertConfiguration() override {
    if (stage_ == Stage::Boot)
      return CHIP_NO_ERROR; // Boot receipt cleanup is driven by marker release.
    if (broker.CurrentOwner() == WB::Owner::None) {
      return CHIP_NO_ERROR;
    }
    if (broker.CurrentOwner() == WB::Owner::Xiaomi)
      return CHIP_NO_ERROR; // Xiaomi's set-up ends by its own rules.
    VerifyOrReturnError(broker.CurrentOwner() == WB::Owner::Matter, CHIP_ERROR_INCORRECT_STATE);
    if (!checked(broker.BeginRollback(WB::Owner::Matter, broker.Generation())))
      uncertain();
    Complete(NC::Status::kUnknownError);
    staged = *broker.RecoveryTarget();
    Stop(true);
    return CHIP_NO_ERROR;
  }
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
  void FabricsChanged(bool committed, unsigned count) {
    if (committed && count) {
      had_fabric_ = true;
      last_removed_ = false;
    } else if (!committed && !count && had_fabric_) {
      had_fabric_ = false;
      last_removed_ = true;
    }
  }
  bool NetworkForgotten() const { return stage_ == Stage::Restart; }
#endif
  void Tick() {
    if (!initialized_)
      return;
    if (cleanup_legacy() != CHIP_NO_ERROR)
      uncertain();
    const auto now = millis();
    if (remove_at_ && now >= remove_at_) {
      remove_at_ = 0;
      Stop(false);
    }
    if (stage_ == Stage::Boot && marker_absent()) {
      restore_ = true;
      StartApplied();
    } else if ((stage_ == Stage::Boot || stage_ == Stage::Stop || stage_ == Stage::Start) &&
               now >= deadline_) {
      uncertain();
    } else if (stage_ == Stage::Connecting && now >= deadline_) {
      stage_ = Stage::Failed;
      if (owner_ == WB::Owner::Xiaomi)
        XiaomiFail(XIAOMI_BLE_NET_STATUS_FAILED);
      else
        Complete(NC::Status::kOtherConnectionFailure);
    }
    if (scan_ && now >= scan_deadline_) {
      esp_wifi_scan_stop();
      ScanDone(false);
    }
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
    CheckLastFabric();
    if (NetworkForgotten() && !restart_queued_)
      restart_queued_ = rvc_schedule_wifi_restart();
#endif
#ifdef RVC_SOFTAP_OWNER
    if (stage_ == Stage::Idle && !scan_ && !connect_) {
      const bool eligible = CanStartXiaomi() && broker.CommittedState() &&
                            !staged.enrollment.account_uid &&
                            !staged.enrollment.ble_registration_present;
      if (rvc_softap::owner::Update(eligible)) {
        // A trial can finish while the empty station is idle. Switch modes
        // with the radio stopped, without replaying storage recovery.
        Stop(true);
        radio_only_ = true;
      }
    }
#endif
#ifdef RVC_SOFTAP
    if (!staged.wifi.ssid_size)
      SoftAPOffer();
#endif
    wifi_ap_record_t current_ap{};
    if (stage_ == Stage::Idle && !scan_ && staged.wifi.ssid_size && now >= deadline_ &&
        esp_wifi_sta_get_ap_info(&current_ap) != ESP_OK) {
      deadline_ = now + 10000;
      esp_wifi_connect();
    }
    if (SystemLayer().StartTimer(System::Clock::Milliseconds32(100), timer, this) != CHIP_NO_ERROR)
      uncertain();
  }
  void Event(const ChipDeviceEvent *e) {
    if (e->Type != DeviceEventType::kESPSystemEvent)
      return;
    const auto &event = e->Platform.ESPSystemEvent;
    if (event.Base == WIFI_EVENT) {
#ifdef RVC_SOFTAP
      rvc_softap::WifiEvent(event.Id);
#endif
      if (event.Id == WIFI_EVENT_SCAN_DONE) {
        ScanDone(true);
      } else if (event.Id == WIFI_EVENT_STA_STOP && stage_ == Stage::Stop) {
#ifdef RVC_SOFTAP_OWNER
        if (radio_only_) {
          radio_only_ = false;
          StartRadio();
          return;
        }
#endif
        StartApplied();
      } else if (event.Id == WIFI_EVENT_STA_START && stage_ == Stage::Start) {
        stage_ = restore_ ? Stage::Idle : Stage::Connecting;
        if (restore_)
          boot_ready.store(true);
        if (staged.wifi.ssid_size && esp_wifi_connect() != ESP_OK) {
          stage_ = Stage::Failed;
#ifdef RVC_SOFTAP
          // The AP has already closed. No disconnect event follows a failed start.
          if (softap_pending_) {
            XiaomiFail(XIAOMI_BLE_NET_STATUS_FAILED);
            return;
          }
#endif
          Complete(NC::Status::kOtherConnectionFailure);
        }
      } else if (event.Id == WIFI_EVENT_STA_CONNECTED) {
        if (stage_ != Stage::Idle && stage_ != Stage::Connecting && stage_ != Stage::Ready)
          return;
        wifi_ap_record_t ap{};
        if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK ||
            strnlen(reinterpret_cast<char *>(ap.ssid), 32) != staged.wifi.ssid_size ||
            memcmp(ap.ssid, staged.wifi.ssid.data(), staged.wifi.ssid_size))
          return;
        if (stage_ == Stage::Connecting && !checked(broker.Associated(owner_, generation_)))
          uncertain();
        associated_ = true;
        Changed(true);
      } else if (event.Id == WIFI_EVENT_STA_DISCONNECTED) {
        ip4_ = ip6_ = associated_ = false;
        if (stage_ == Stage::Connecting && owner_ == WB::Owner::Xiaomi) {
          // A refused key ends the set-up; anything else is tried again until the deadline.
          (void)broker.LinkLost(owner_, generation_);
          if (wrong_password(event.Data.WiFiStaDisconnected.reason)) {
            stage_ = Stage::Failed;
            XiaomiFail(XIAOMI_BLE_NET_STATUS_BAD_PASSWORD);
          } else if (esp_wifi_connect() != ESP_OK) {
            stage_ = Stage::Failed;
            XiaomiFail(XIAOMI_BLE_NET_STATUS_FAILED);
          }
          return;
        }
        if (stage_ == Stage::Ready || stage_ == Stage::Connecting) {
          (void)broker.LinkLost(WB::Owner::Matter, generation_);
          stage_ = Stage::Failed;
          Complete(NC::Status::kOtherConnectionFailure);
        }
        Changed(false);
      }
    } else if (event.Base == IP_EVENT) {
#ifdef RVC_SOFTAP
      rvc_softap::IpEvent(event.Id);
#endif
      if (stage_ != Stage::Connecting && stage_ != Stage::Ready)
        return;
      if (!associated_)
        return;
      auto *station = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
      if (!station || !esp_netif_is_netif_up(station))
        return;
      esp_netif_ip_info_t ipv4{};
      if (event.Id == IP_EVENT_STA_GOT_IP && event.Data.IpGotIp.esp_netif == station &&
          event.Data.IpGotIp.ip_info.ip.addr != 0 &&
          esp_netif_get_ip_info(station, &ipv4) == ESP_OK &&
          ipv4.ip.addr == event.Data.IpGotIp.ip_info.ip.addr) {
        ip4_ = true;
      } else if (event.Id == IP_EVENT_GOT_IP6 && event.Data.IpGotIp6.esp_netif == station) {
        const auto &ip = event.Data.IpGotIp6.ip6_info.ip;
        ip6_ = (ip.addr[0] || ip.addr[1] || ip.addr[2] || ip.addr[3]) &&
               reinterpret_cast<const uint8_t *>(ip.addr)[0] != 0xff;
      } else if (event.Id == IP_EVENT_STA_LOST_IP) {
        ip4_ = false;
      } else {
        return;
      }
      if (!ip4_ && !ip6_ && stage_ == Stage::Ready) {
        (void)broker.LinkLost(WB::Owner::Matter, generation_);
        if (!checked(broker.Associated(WB::Owner::Matter, generation_)))
          uncertain();
        stage_ = Stage::Connecting;
        deadline_ = millis() + 35000;
      } else if ((ip4_ || ip6_) && stage_ == Stage::Connecting) {
        if (!checked(broker.IpReady(owner_, generation_)))
          uncertain();
        stage_ = Stage::Ready;
        if (owner_ == WB::Owner::Xiaomi) {
          XiaomiCommit();
          return;
        }
        Complete(NC::Status::kSuccess);
      }
    }
  }
  // Xiaomi's set-up has a network with an address: the decision is taken here, as nothing else
  // confirms it (docs/XIAOMI_BLE.md, "Wi-Fi provisioning").
  void XiaomiCommit() {
    if (!checked(broker.DecideCommit(WB::Owner::Xiaomi, generation_)) ||
        !checked(broker.FinishCommit(WB::Owner::Xiaomi, generation_, staged)))
      uncertain();
    Publish();
    owner_ = WB::Owner::Matter;
    stage_ = Stage::Idle;
    xiaomi_status.store(XIAOMI_BLE_NET_STATUS_ADDRESSED);
#ifdef RVC_SOFTAP
    if (softap_pending_) {
      softap_pending_ = false;
      rvc_softap::Report(rvc_softap::Outcome::Committed);
    }
#endif
  }
  // On a unit without a network, a fabric or a transaction in progress only.
  void XiaomiStart(const xiaomi_ble_net_candidate_t &request,
                   const std::array<uint8_t, 12> &token) {
    if (!initialized_ || !CanStartXiaomi()) {
      xiaomi_status.store(XIAOMI_BLE_NET_STATUS_IDLE); // Refused without a word, as stock.
      return;
    }
    WB::State next = staged;
    next.wifi = WB::Wifi{};
    next.wifi.ssid_size = strnlen(request.ssid, sizeof(next.wifi.ssid));
    next.wifi.password_size = strnlen(request.password, sizeof(next.wifi.password));
    memcpy(next.wifi.ssid.data(), request.ssid, next.wifi.ssid_size);
    memcpy(next.wifi.password.data(), request.password, next.wifi.password_size);
    next.enrollment.ble_registration_present = true;
    next.enrollment.ble_registration = token;
    auto code = next.enrollment.cloud_region;
    if (strnlen(request.region, sizeof(request.region)) == 2)
      memcpy(code.data(), request.region, code.size());
    const auto *region = deployment_region::Find(code);
    if (!region)
      ESP_LOGE("wifi_broker", "%s", deployment_region::Unknown);
    if (!next.wifi.ssid_size)
      xiaomi_status.store(XIAOMI_BLE_NET_STATUS_BAD_SSID);
    else if (!xiaomi_wifi_setup::Apply(next, request.account, request.gmt_offset, region) ||
             !BeginXiaomi(next, SetupSource::BLE))
      xiaomi_status.store(XIAOMI_BLE_NET_STATUS_FAILED);
    WB::Wipe(&next, sizeof(next));
  }
  // The Cloud's unbind (miIO.restore): the account leaves the journal, nothing else. Not
  // published: the Cloud session that carries the request must still answer it, and the restart
  // that follows applies it (docs/XIAOMI_CLOUD.md, "Unbinding").
  bool ForgetAccount() {
    if (!initialized_ || connect_ || scan_)
      return false;
#if !(defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1)
    if (!release_stock_account()) // first: with it the next start would bind the unit again
      return false;
#endif
    if (!checked(broker.ForgetAccount()))
      return false;
    WB::ForgetOwner(staged.enrollment);
    return true;
  }
  bool SetAccount(uint64_t account, const deployment_region::Entry &region, int32_t gmt_offset) {
    return initialized_ && !connect_ && !scan_ &&
           checked(broker.SetAccount(account, region, gmt_offset));
  }
  void XiaomiCancel() {
    if (broker.CurrentOwner() == WB::Owner::Xiaomi && owner_ == WB::Owner::Xiaomi)
      XiaomiFail(XIAOMI_BLE_NET_STATUS_IDLE);
  }
  CHIP_ERROR PrepareComplete(uint8_t index, WB::FabricOperation operation) {
    if (broker.CurrentOwner() == WB::Owner::Xiaomi)
      return CHIP_ERROR_INCORRECT_STATE;
    if (broker.CurrentOwner() == WB::Owner::None)
      return CHIP_NO_ERROR;
    return checked(broker.BindFabric(index, operation)) ? CHIP_NO_ERROR
                                                        : CHIP_ERROR_INCORRECT_STATE;
  }
  void Finalize() {
    if (broker.CurrentOwner() != WB::Owner::Matter)
      return;
    if (broker.DurablePhase() == WB::Phase::Prepared &&
        !checked(broker.DecideCommit(WB::Owner::Matter, broker.Generation())))
      uncertain();
    Server::GetInstance().GetFailSafeContext().DisarmFailSafe();
    if (!marker_absent())
      uncertain();
    if (!staged.wifi.ssid_size) {
      // Decision is durable; defer radio shutdown so the CASE response can be queued.
      commit_materialize_ = true;
      remove_at_ = millis() + 1000;
      return; // Keep the committed receipt until actual empty-config readback.
    }
    if (!checked(broker.FinishCommit(WB::Owner::Matter, broker.Generation(), staged)))
      uncertain();
    Publish();
    stage_ = Stage::Idle;
  }
} driver;

class Breadcrumb final : public chip::app::Clusters::BreadCrumbTracker {
public:
  void SetBreadCrumb(uint64_t value) override {
    chip::app::Clusters::GeneralCommissioning::Instance()->SetBreadCrumb(value);
  }
} breadcrumb;
chip::app::LazyRegisteredServerCluster<chip::app::Clusters::NetworkCommissioningCluster> cluster;
void init(uint16_t endpoint) {
  using chip::app::Clusters::NetworkCommissioningCluster;
  if (!cluster.IsConstructed())
    cluster.Create(endpoint, &driver,
                   NetworkCommissioningCluster::Context{
                       breadcrumb, Server::GetInstance().GetFailSafeContext(), PlatformMgr(),
                       DeviceControlServer::DeviceControlSvr()});
  VerifyOrDie(cluster.Cluster().Init() == CHIP_NO_ERROR);
  VerifyOrDie(esp_matter::data_model::provider::get_instance().registry().Register(
                  cluster.Registration()) == CHIP_NO_ERROR);
}
void shutdown(uint16_t, chip::app::ClusterShutdownType type) {
  if (cluster.IsConstructed()) {
    (void)esp_matter::data_model::provider::get_instance().registry().Unregister(&cluster.Cluster(),
                                                                                 type);
    cluster.Cluster().Deinit();
  }
}
} // namespace

bool wifi_broker_configure() {
  auto *root = esp_matter::endpoint::get(0);
  auto *nc = esp_matter::cluster::get(root, chip::app::Clusters::NetworkCommissioning::Id);
  return nc && esp_matter::cluster::set_init_and_shutdown_callbacks(nc, init, shutdown) == ESP_OK;
}

extern "C" CHIP_ERROR threeh_wifi_boot() {
  boot_ready.store(false);
  ReturnErrorOnFailure(ConnectivityMgr().SetWiFiStationMode(
      ConnectivityManager::kWiFiStationMode_ApplicationControlled));
  wifi_config_t config{};
  WB::State bootstrap;
  WB::Blob existing;
  Result state = storage.Read(existing);
  WB::Wipe(existing.data(), existing.size());
  VerifyOrReturnError(state == Result::Ok || state == Result::Missing,
                      CHIP_ERROR_PERSISTED_STORAGE_FAILED);
  bool ok = esp_wifi_get_config(WIFI_IF_STA, &config) == ESP_OK;
  if (state == Result::Missing)
    ok = ok && wifi_from_idf(config, bootstrap.wifi) && load_factory(bootstrap.enrollment);
  bootstrap.radio_country = deployment_region::Find(bootstrap.enrollment.cloud_region)->radio;
  if (ok && state == Result::Missing)
    load_stock(bootstrap);
  WB::Wipe(&config, sizeof(config));
  auto &kvs = PersistedStorage::KeyValueStoreMgr();
  uint8_t ssid[32]{}, pass[64]{};
  size_t ns = 0, np = 0;
  CHIP_ERROR se = kvs.Get("wifi-ssid", ssid, sizeof(ssid), &ns);
  CHIP_ERROR pe = kvs.Get("wifi-pass", pass, sizeof(pass), &np);
  bool sm = se == CHIP_ERROR_PERSISTED_STORAGE_VALUE_NOT_FOUND;
  bool pm = pe == CHIP_ERROR_PERSISTED_STORAGE_VALUE_NOT_FOUND;
  ok = ok && (sm || se == CHIP_NO_ERROR) && (pm || pe == CHIP_NO_ERROR);
  if (state == Result::Missing) {
    ok = ok && sm == pm;
    ok = ok && ns <= sizeof(ssid) && np <= sizeof(pass);
    if (ok && !sm && !pm) {
      bootstrap.wifi.ssid.fill(0);
      bootstrap.wifi.password.fill(0);
      memcpy(bootstrap.wifi.ssid.data(), ssid, ns);
      memcpy(bootstrap.wifi.password.data(), pass, np);
      bootstrap.wifi.ssid_size = ns;
      bootstrap.wifi.password_size = np;
    }
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1 && !RVC_BENCH_J1
    // B6 saves its station on Matter commit. A surviving fabric used that network,
    // even if stock left an older one in IDF or minvs. A broker journal (including
    // the reset tombstone) or an SDK network always wins. Keep J1 for rollback.
    auto &wifi = bootstrap.wifi;
    matter_store_state_t store{};
    size_t available;
    if (ok && sm && pm &&
        ((!wifi.ssid_size && !wifi.password_size) ||
         (matter_storage_read(&store, &available) && store.fabrics))) {
      struct {
        char ssid[32], password[64];
      } profile{};
      size_t size = 0;
      CHIP_ERROR err = kvs.Get("rvc-sta-v1", &profile, sizeof(profile), &size);
      if (err == CHIP_NO_ERROR && size == sizeof(profile)) {
        // Check the entire record, including zero padding. Never silently truncate
        // or persist an empty journal over a failed migration.
        memcpy(wifi.ssid.data(), profile.ssid, sizeof(profile.ssid));
        memcpy(wifi.password.data(), profile.password, sizeof(profile.password));
        wifi.ssid_size = strnlen(profile.ssid, sizeof(profile.ssid));
        wifi.password_size = strnlen(profile.password, sizeof(profile.password));
        ok = wifi.ssid_size && WB::Valid(bootstrap);
      } else {
        ok = err == CHIP_ERROR_PERSISTED_STORAGE_VALUE_NOT_FOUND;
      }
      WB::Wipe(&profile, sizeof(profile));
    }
#endif
  }
  WB::Wipe(ssid, sizeof(ssid));
  WB::Wipe(pass, sizeof(pass));
  if (ok)
    ok = broker.Open(bootstrap) == Result::Ok;
  WB::Wipe(&bootstrap, sizeof(bootstrap));
  VerifyOrReturnError(ok, CHIP_ERROR_PERSISTED_STORAGE_FAILED);
  staged = *broker.RecoveryTarget();
  VerifyOrReturnError(apply(staged), CHIP_ERROR_INTERNAL);
  // The stock firmware leaves its soft-AP mode in the driver's NVS and the SDK adds the station to
  // it. This image has no soft-AP, so the driver refuses to start in that mode: a station only.
  // Set after apply() chose RAM storage, so the stock setting stays as it was for a rollback.
  wifi_mode_t mode = WIFI_MODE_NULL;
  VerifyOrReturnError(esp_wifi_get_mode(&mode) == ESP_OK &&
                          (mode == WIFI_MODE_STA || esp_wifi_set_mode(WIFI_MODE_STA) == ESP_OK),
                      CHIP_ERROR_INTERNAL);
  // A rollback image only understands these keys. Retain them until OTA is
  // validated, then remove them with readback before admitting commissioning.
  legacy_cleanup_pending = !sm || !pm;
  ReturnErrorOnFailure(cleanup_legacy());
  boot_loaded = true;
  // Bluetooth LE is for setting up a network: a unit that has one does not start it
  // (main/ble_policy.h). The network is the one this start goes on with, after recovery.
  threeh_ble_boot(staged.wifi.ssid_size != 0);
  return CHIP_NO_ERROR;
}
extern "C" CHIP_ERROR threeh_wifi_prepare_complete(uint8_t index, uint8_t operation) {
  // Runs after the SDK authenticated the request and before it commits anything. AddNOC and
  // UpdateNOC were admitted with room for the commit (main/matter_lifecycle.cpp) and the store
  // gate keeps that room; this is the same test once more, at the last point where a refusal
  // is clean: the SDK deletes a fabric whose update fails half-way. Refusing here leaves the
  // fail-safe armed, and its expiry reverts the pending operation without touching what was
  // committed before.
  auto fabric_operation = static_cast<WB::FabricOperation>(operation);
  if ((fabric_operation == WB::FabricOperation::Add ||
       fabric_operation == WB::FabricOperation::Update) &&
      !matter_storage_room_for_commit()) {
    ESP_LOGE("wifi_broker", "No storage for fabric commit");
    return CHIP_ERROR_NO_MEMORY;
  }
  return driver.PrepareComplete(index, fabric_operation);
}
extern "C" uint64_t threeh_wifi_generation(uint8_t index, bool addition) {
  return broker.CurrentOwner() == WB::Owner::Matter && broker.FabricIndex() == index &&
                 broker.Operation() ==
                     (addition ? WB::FabricOperation::Add : WB::FabricOperation::Update)
             ? broker.Generation()
             : 0;
}
extern "C" CHIP_ERROR threeh_wifi_decide(uint64_t generation, uint8_t index, bool addition) {
  if (generation == 0)
    return CHIP_NO_ERROR;
  if (generation != threeh_wifi_generation(index, addition) ||
      !checked(broker.DecideCommit(WB::Owner::Matter, generation)))
    uncertain();
  Server::GetInstance().GetFailSafeContext().DisarmFailSafe();
  return CHIP_NO_ERROR;
}
extern "C" CHIP_ERROR threeh_wifi_recover_marker(uint64_t generation, uint8_t index, bool addition,
                                                 bool *preserve) {
  *preserve = false;
  if (!generation)
    return CHIP_NO_ERROR;
  VerifyOrReturnError(boot_loaded && generation == threeh_wifi_generation(index, addition),
                      CHIP_ERROR_PERSISTED_STORAGE_FAILED);
  *preserve = broker.DurablePhase() == WB::Phase::Committed;
  return CHIP_NO_ERROR;
}
extern "C" void threeh_wifi_storage_fault() { uncertain(); }
extern "C" void threeh_wifi_factory_reset() {
  WB::Blob blob;
  WB::Record empty;
  if (storage.Read(blob) != Result::Ok || !WB::Decode(blob, empty))
    uncertain();
  // A factory reset forgets the WLAN and what the owner bound: the Xiaomi account, the Cloud
  // switch, the BLE registration and the time offset; the LAN token is replaced below. It keeps
  // the Cloud region and the radio country (docs/STORAGE_MAP.md). The record is a tombstone, so
  // the next start cannot resurrect a factory/bootstrap snapshot.
  WB::State retained = empty.phase == WB::Phase::Prepared ? empty.previous : empty.candidate;
  retained.wifi = WB::Wifi{};
  WB::ForgetOwner(retained.enrollment);
#if !(defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1)
  // The original settings too, and first: a cut from here on leaves an account to nobody.
  if (!release_stock_account()) {
    WB::Wipe(&retained, sizeof(retained));
    uncertain();
  }
#endif
  // A new LAN token, so that whoever held the old one has no access after the reset. Record
  // first, journal second: a cut in between leaves the old token in use and the reset not done,
  // and the next reset draws again.
  if (retained.enrollment.lan_token_present &&
      (!WB::RenewToken(retained.enrollment, esp_fill_random) ||
       !renew_record(retained.enrollment))) {
    WB::Wipe(&retained, sizeof(retained));
    uncertain();
  }
  empty.previous = empty.candidate = retained;
  // Preserve a matching receipt if reset interrupted a joint transaction. Reset
  // authorizes removal; a surviving SDK marker must take its rollback path.
  if (empty.fabric_operation != WB::FabricOperation::None) {
    empty.phase = WB::Phase::Prepared;
  } else {
    empty.phase = WB::Phase::Steady;
    empty.owner = WB::Owner::None;
  }
  if (!WB::Encode(empty, blob) || storage.Write(blob) != Result::Ok)
    uncertain();
  WB::Wipe(&retained, sizeof(retained));
  WB::Wipe(&empty, sizeof(empty));
  WB::Wipe(blob.data(), blob.size());
}
// Asked by the SDK before ArmFailSafe; a refusal is answered BusyWithOtherAdmin, with nothing
// in the SDK's log. Every refusal says why here.
extern "C" bool threeh_wifi_can_arm() {
  const char *why = nullptr;
  // Older rollback images cannot interpret a new joint receipt.
  if (ota_pending())
    why = "the running image is on trial (boot health may still return to the previous one)";
  else if (legacy_cleanup_pending)
    why = "the stock network enrollment is still being cleaned up";
  else if (!boot_loaded)
    why = "the network broker has not loaded its state yet";
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
  else if (driver.NetworkForgotten())
    why = "restarting with an empty station";
#endif
  else if (broker.Blocked())
    why = "the network broker is blocked (storage outcome uncertain)";
  else if (broker.RecoveryTarget())
    why = "the network broker is recovering an interrupted change";
  else if (!broker.CommittedState() && !(broker.CurrentOwner() == WB::Owner::Matter &&
                                         broker.DurablePhase() == WB::Phase::Prepared))
    why = "no committed network and no prepared Matter change";
  if (why)
    ESP_LOGW("wifi_broker", "ArmFailSafe refused (BusyWithOtherAdmin): %s", why);
  return !why;
}
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
extern "C" void wifi_broker_rvc_fabrics_changed(bool committed, unsigned count) {
  driver.FabricsChanged(committed, count);
}
extern "C" bool wifi_broker_rvc_restart_pending() { return driver.NetworkForgotten(); }
#endif
extern "C" bool wifi_broker_boot_ready() { return boot_ready.load(); }
extern "C" bool wifi_broker_network_configured() {
  return boot_ready.load() && staged.wifi.ssid_size != 0;
}
// What the boot health check asks (main/boot_health_core.h): association shows that the access
// point is there and took the password, the address that traffic passes both ways.
extern "C" bool wifi_broker_station_addressed() {
  wifi_ap_record_t ap{};
  esp_netif_ip_info_t ipv4{};
  auto *station = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  return wifi_broker_network_configured() && esp_wifi_sta_get_ap_info(&ap) == ESP_OK &&
         strnlen(reinterpret_cast<char *>(ap.ssid), 32) == staged.wifi.ssid_size &&
         !memcmp(ap.ssid, staged.wifi.ssid.data(), staged.wifi.ssid_size) && station &&
         esp_netif_is_netif_up(station) && esp_netif_get_ip_info(station, &ipv4) == ESP_OK &&
         ipv4.ip.addr != 0;
}
extern "C" bool wifi_broker_get_or_provision_lan_token(uint8_t out[16]) {
  if (!out)
    return false;
  memset(out, 0, 16);
  const WB::State *committed = broker.CommittedState();
  if (!boot_loaded || !committed)
    return false;

  std::array<uint8_t, 16> token{};
  bool record_present = false, identity_complete = false;
  if (!read_record_token(token, record_present, identity_complete))
    return false;
  const auto &enrollment = committed->enrollment;
  if (enrollment.lan_token_present) {
    // The journal remains authoritative during an interrupted factory reset: that path writes
    // the replacement to the Xiaomi record first, then the journal. Until the second write,
    // the old token is still the one the running LAN service accepts.
    if (!WB::UsableToken(enrollment.lan_token)) {
      WB::Wipe(token.data(), token.size());
      return false;
    }
    token = enrollment.lan_token;
  } else if (!record_present) {
    esp_fill_random(token.data(), token.size());
    if (!WB::UsableToken(token)) {
      WB::Wipe(token.data(), token.size());
      return false;
    }
  }
  const bool update_record = !record_present || !identity_complete;
  const bool update_journal = !enrollment.lan_token_present;
  if (update_record || update_journal) {
    if (!xiaomi_enrollment().Pause()) {
      WB::Wipe(token.data(), token.size());
      return false;
    }
    WB::Enrollment next = enrollment;
    next.lan_token_present = true;
    next.lan_token = token;
    bool ok = true;
    if (update_record) {
      std::array<uint8_t, 16> readback{};
      bool present = false, complete = false;
      const bool generated = !record_present && !enrollment.lan_token_present;
      ok = write_record(next, generated) && read_record_token(readback, present, complete) &&
           present && complete && readback == token;
      WB::Wipe(readback.data(), readback.size());
    }
    if (ok && update_journal) {
      Result result = broker.ProvisionLanToken(token);
      if (result == Result::StorageError || broker.Blocked())
        uncertain();
      ok = result == Result::Ok;
    }
    if (ok)
      staged.enrollment = broker.CommittedState()->enrollment;
    // Apply the same last-fabric policy here as on the next boot.
    driver.Publish();
    WB::Wipe(&next, sizeof(next));
    if (!ok) {
      WB::Wipe(token.data(), token.size());
      return false;
    }
  }
  memcpy(out, token.data(), token.size());
  WB::Wipe(token.data(), token.size());
  return true;
}
extern "C" CHIP_ERROR threeh_wifi_finalize() {
  driver.Finalize();
  return CHIP_NO_ERROR;
}

// The NimBLE host's requests, carried out on the CHIP task. One at a time: a request while the
// previous one waits is dropped, as the phone repeats nothing and the status tells it the rest.
extern "C" void threeh_wifi_xiaomi_start(const xiaomi_ble_net_candidate_t *candidate,
                                         const uint8_t registration[12]) {
  if (xiaomi_queued.exchange(true))
    return;
  // Until the CHIP task decides, the phone hears that the set-up started, not an older result.
  xiaomi_status.store(XIAOMI_BLE_NET_STATUS_STARTED);
  xiaomi_request = *candidate;
  memcpy(xiaomi_registration.data(), registration, xiaomi_registration.size());
  if (PlatformMgr().ScheduleWork(
          [](intptr_t) {
            driver.XiaomiStart(xiaomi_request, xiaomi_registration);
            WB::Wipe(&xiaomi_request, sizeof(xiaomi_request));
            WB::Wipe(xiaomi_registration.data(), xiaomi_registration.size());
            xiaomi_queued.store(false);
          },
          0) != CHIP_NO_ERROR) {
    WB::Wipe(&xiaomi_request, sizeof(xiaomi_request));
    xiaomi_status.store(XIAOMI_BLE_NET_STATUS_IDLE);
    xiaomi_queued.store(false);
  }
}
extern "C" void threeh_wifi_xiaomi_cancel() {
  (void)PlatformMgr().ScheduleWork([](intptr_t) { driver.XiaomiCancel(); }, 0);
}
extern "C" uint8_t threeh_wifi_xiaomi_status() { return xiaomi_status.load(); }
extern "C" wifi_broker_account_t wifi_broker_set_account(uint64_t account, const char region[2],
                                                         int32_t gmt_offset) {
  static struct {
    uint64_t account;
    const deployment_region::Entry *region;
    int32_t gmt_offset;
  } request;
  static std::atomic<uint8_t> outcome{1};
  const auto *entry =
      deployment_region::Find({{static_cast<uint8_t>(region[0]), static_cast<uint8_t>(region[1])}});
  if (!entry)
    return WIFI_BROKER_ACCOUNT_REGION;
  if (!outcome.load())
    return WIFI_BROKER_ACCOUNT_BUSY; // The task has not taken the one before.
  request = {account, entry, gmt_offset};
  outcome.store(0);
  if (PlatformMgr().ScheduleWork(
          [](intptr_t) {
            bool ok = driver.SetAccount(request.account, *request.region, request.gmt_offset);
            WB::Wipe(&request, sizeof(request));
            outcome.store(ok ? 1 : 2);
          },
          0) != CHIP_NO_ERROR) {
    WB::Wipe(&request, sizeof(request));
    outcome.store(2);
    return WIFI_BROKER_ACCOUNT_BUSY;
  }
  for (unsigned i = 0; i < 200 && !outcome.load(); ++i)
    vTaskDelay(pdMS_TO_TICKS(10));
  return outcome.load() == 1 ? WIFI_BROKER_ACCOUNT_SET : WIFI_BROKER_ACCOUNT_BUSY;
}
extern "C" bool wifi_broker_forget_account() {
  static std::atomic<uint8_t> outcome;
  outcome.store(0);
  if (PlatformMgr().ScheduleWork([](intptr_t) { outcome.store(driver.ForgetAccount() ? 1 : 2); },
                                 0) != CHIP_NO_ERROR)
    return false;
  for (unsigned i = 0; i < 200 && !outcome.load(); ++i)
    vTaskDelay(pdMS_TO_TICKS(10));
  return outcome.load() == 1;
}
