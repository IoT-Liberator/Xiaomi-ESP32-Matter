#define WIFI_BROKER_PLATFORM_HOST_TEST
#include "main/miio_wire.h"
#include "main/wifi_broker_platform.cpp"
#include <cstdio>

#ifdef RVC_SOFTAP
// This fixture represents only the authorized transport, outside the transaction core.
namespace rvc_softap {
Offer input;
bool active, ready;
Outcome last;
void Deactivate() {
  active = ready = false;
  wifi_broker::Wipe(&input, sizeof(input));
}
bool Configure(bool enabled) {
  active = enabled;
  return true;
}
void WifiEvent(int32_t) {}
void IpEvent(int32_t) {}
bool Take(Offer &offer) {
  if (!ready || !active)
    return false;
  offer = input;
  ready = false;
  wifi_broker::Wipe(&input, sizeof(input));
  return true;
}
void Report(Outcome outcome) {
  if (outcome == Outcome::Staged)
    assert(active && broker.CurrentOwner() == wifi_broker::Owner::Xiaomi);
  last = outcome;
}
#ifdef RVC_SOFTAP_OWNER
// The driver supplies eligibility. Model the one-shot AP window with the fixture clock.
namespace owner {
constexpr uint64_t duration_ms = 30 * 60 * 1000;
uint64_t until;
bool finished;
bool Active() { return until && fixture::now < until; }
bool Update(bool eligible) {
  if (until) {
    if (eligible && Active())
      return false;
    until = 0;
    finished = true;
    return true;
  }
  if (!eligible || finished)
    return false;
  until = fixture::now + duration_ms;
  return true;
}
void Clear() {
  until = 0;
  finished = false;
}
} // namespace owner
#endif
} // namespace rvc_softap
#endif

// The decisions the driver takes from elsewhere (main/boot_health.h,
// main/matter_storage_guard.h), under the fixture's control.
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
namespace fixture {
bool lan_answered, restart_busy;
unsigned restart_requests, restarts;
} // namespace fixture
extern "C" bool xiaomi_lan_answered(void) { return fixture::lan_answered; }
extern "C" bool rvc_schedule_wifi_restart(void) {
  ++fixture::restart_requests;
  if (fixture::restart_busy)
    return false;
  ++fixture::restarts;
  return true;
}
#endif
extern "C" bool boot_health_may_return(void) { return fixture::ota_pending; }
static bool from_stock;
extern "C" bool boot_health_from_stock(void) { return from_stock; }
extern "C" bool matter_storage_room_for_commit(void) { return fixture::storage_room; }
extern "C" bool matter_storage_read(matter_store_state_t *state, size_t *available) {
  state->fabrics = fixture::fabrics;
  *available = 0;
  return true;
}

#ifdef RVC_SOFTAP_OWNER
static unsigned journal_writes;
#endif
namespace wifi_broker {
Result NvsStorage::Read(Blob &out) {
  if (!fixture::record_present)
    return Result::Missing;
  out = fixture::record;
  return Result::Ok;
}
Result NvsStorage::Write(const Blob &value) {
#ifdef RVC_SOFTAP_OWNER
  ++journal_writes;
#endif
  if (fixture::fail_write && !fixture::persist_on_error)
    return Result::StorageError;
  fixture::record = value;
  fixture::record_present = true;
  return fixture::fail_write ? Result::StorageError : Result::Ok;
}
} // namespace wifi_broker
/* main/ble_policy.cpp: what the broker's boot told it, -1 before any boot. */
static int ble_boot_network = -1;
extern "C" void threeh_ble_boot(bool network_configured) { ble_boot_network = network_configured; }
namespace {
using Status = NC::Status;
struct Callback : NC::WiFiDriver::ConnectCallback {
  unsigned calls = 0;
  Status result = Status::kUnknownError;
  void OnResult(Status s, chip::CharSpan, int32_t) override {
    ++calls;
    result = s;
  }
};
struct Scan : NC::WiFiDriver::ScanCallback {
  unsigned calls = 0;
  Status result = Status::kUnknownError;
  void OnFinished(Status s, chip::CharSpan, NC::ESPScanResponseIterator *) override {
    ++calls;
    result = s;
  }
};
struct NetworkStatus : NC::WiFiDriver::NetworkStatusChangeCallback {
  void OnNetworkingStatusChange(Status, chip::Optional<chip::ByteSpan>,
                                chip::Optional<int32_t>) override {}
} status;
chip::ByteSpan bytes(const char *s) { return {reinterpret_cast<const uint8_t *>(s), strlen(s)}; }
void emit(int id, uint8_t reason = 0) {
  if (id == WIFI_EVENT_STA_CONNECTED)
    fixture::associated = true;
  if (id == WIFI_EVENT_STA_DISCONNECTED)
    fixture::associated = false;
  chip::DeviceLayer::ChipDeviceEvent e;
  e.Platform.ESPSystemEvent.Base = id >= IP_EVENT_STA_GOT_IP ? IP_EVENT : WIFI_EVENT;
  e.Platform.ESPSystemEvent.Id = id;
  e.Platform.ESPSystemEvent.Data.WiFiStaDisconnected.reason = reason;
  driver.Event(&e);
}
void reset(const char *ssid = "saved", bool boot = true) {
  driver.Shutdown();
  driver.~Driver();
  new (&driver) Driver;
  broker.~Broker();
  new (&broker) WB::Broker(storage);
  staged = WB::State{};
  boot_loaded = false;
  legacy_cleanup_pending = false;
  assert(xiaomi_enrollment().Pause());
  fixture::now = 0;
  fixture::config = wifi_config_t{};
  memcpy(fixture::config.sta.ssid, ssid, strlen(ssid));
  fixture::started = fixture::associated = fixture::marker = fixture::fail_write =
      fixture::record_present = false;
  fixture::starts = fixture::stops = fixture::connects = fixture::clears = 0;
  fixture::wifi_error = fixture::connect_error = fixture::timer_error = fixture::schedule_error = 0;
  fixture::factory = false;
  fixture::identity = true;
  fixture::persist_on_error = false;
  fixture::ota_pending = false;
  fixture::storage_room = true;
  fixture::factory_error = 0;
  fixture::region_error = ESP_ERR_NVS_NOT_FOUND;
  fixture::region = 0;
  fixture::country[0] = 0;
  fixture::country_error = 0;
  fixture::country_stuck = false;
  fixture::countries = 0;
  fixture::legacy.clear();
  fixture::enrollment_record();
  fixture::xiaomi_write_error = 0;
  fixture::xiaomi_writes = 0;
  fixture::random.clear();
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
  fixture::lan_answered = fixture::restart_busy = false;
  fixture::restart_requests = fixture::restarts = 0;
#endif
  fixture::fabrics = 0;
  fixture::mode = WIFI_MODE_STA;
  fixture::failsafe = false;
  fixture::schedule_work_error = 0;
  fixture::work = nullptr;
  xiaomi_status.store(XIAOMI_BLE_NET_STATUS_IDLE);
  xiaomi_queued.store(false);
  if (boot) {
    ble_boot_network = -1;
    assert(threeh_wifi_boot() == 0);
    /* Bluetooth LE stays off exactly when the recovered network is configured (step 2). */
    assert(ble_boot_network == (staged.wifi.ssid_size != 0));
    assert(driver.Init(&status) == 0);
    emit(WIFI_EVENT_STA_START);
    if (*ssid)
      emit(WIFI_EVENT_STA_CONNECTED);
  }
}
void reach_ip(Callback &cb) {
  emit(IP_EVENT_STA_GOT_IP); // Stale IP before stop/start must not finish connect.
  assert(cb.calls == 0);
  emit(WIFI_EVENT_STA_STOP);
  emit(WIFI_EVENT_STA_START);
  emit(WIFI_EVENT_STA_CONNECTED);
  assert(cb.calls == 0); // Association alone isn't commissioning success.
  emit(IP_EVENT_STA_GOT_IP);
  assert(cb.calls == 1 && cb.result == Status::kSuccess);
}
void complete(uint8_t operation = 3) {
  assert(threeh_wifi_prepare_complete(1, operation) == 0);
  if (operation != 3) {
    auto generation = threeh_wifi_generation(1, operation == 1);
    assert(generation);
    assert(threeh_wifi_decide(generation, 1, operation == 1) == 0);
  }
  assert(threeh_wifi_finalize() == 0);
}
void ExistingNetwork() {
  reset();
  fixture::ota_pending = true;
  test_last_log[0] = 0;
  assert(!threeh_wifi_can_arm());
  assert(strstr(test_last_log, "ArmFailSafe refused") && strstr(test_last_log, "on trial"));
  fixture::ota_pending = false;
  auto *networks = driver.GetNetworks();
  NC::Network n;
  assert(networks->Count() == 1 && networks->Next(n) && n.connected && !networks->Next(n));
  networks->Release();
  unsigned connects = fixture::connects;
  fixture::now = 100000;
  driver.Tick();
  assert(fixture::connects == connects); // Stable idle network must not be reconnected every tick.
  Callback callback;
  driver.ConnectNetwork(bytes("saved"), &callback); // No preceding Add.
  assert(fixture::stops == 1 && callback.calls == 0);
  reach_ip(callback);
  complete();
  assert(broker.CommittedState());
  XiaomiEnrollment::Snapshot snapshot;
  assert(xiaomi_enrollment().Read(snapshot));
  auto epoch = snapshot.epoch;
  assert(driver.RevertConfiguration() == 0); // Unrelated fail-safe leaves sessions alone.
  assert(xiaomi_enrollment().Read(snapshot) && snapshot.epoch == epoch);
}
void PasswordAndBusy() {
  reset();
  XiaomiEnrollment::Snapshot snapshot;
  assert(xiaomi_enrollment().Read(snapshot));
  assert(xiaomi_enrollment().Acquire(snapshot.epoch));
  chip::MutableCharSpan debug;
  uint8_t index;
  assert(driver.AddOrUpdateNetwork(bytes("saved"), bytes("new-password"), debug, index) ==
         Status::kUnknownError);
  assert(xiaomi_enrollment().Current(snapshot.epoch)); // Busy admission must not cause outage.
  xiaomi_enrollment().Release();
  assert(xiaomi_enrollment().Read(snapshot));
  assert(driver.AddOrUpdateNetwork(bytes("saved"), bytes("new-password"), debug, index) ==
         Status::kSuccess);
  assert(!xiaomi_enrollment().Read(snapshot));
  Callback callback;
  driver.ConnectNetwork(bytes("saved"), &callback);
  reach_ip(callback);
  assert(!strcmp(reinterpret_cast<const char *>(fixture::config.sta.password), "new-password"));
  complete(1);
  assert(broker.CommittedState() && threeh_wifi_can_arm());
}
void RollbackAndTimeout() {
  reset();
  chip::MutableCharSpan debug;
  uint8_t index;
  assert(driver.AddOrUpdateNetwork(bytes("saved"), bytes("new-password"), debug, index) ==
         Status::kSuccess);
  Callback callback;
  driver.ConnectNetwork(bytes("saved"), &callback);
  emit(WIFI_EVENT_STA_STOP);
  emit(WIFI_EVENT_STA_START);
  fixture::now += 36000;
  driver.Tick();
  assert(callback.calls == 1 && callback.result == Status::kOtherConnectionFailure);
  assert(driver.RevertConfiguration() == 0);
  emit(IP_EVENT_STA_GOT_IP); // Late IP cannot turn rollback into a commit.
  emit(WIFI_EVENT_STA_STOP);
  emit(WIFI_EVENT_STA_START);
  assert(fixture::config.sta.password[0] == 0 && broker.CommittedState());
  assert(callback.calls == 1);
}
void RemovalAndRestage() {
  reset();
  chip::MutableCharSpan debug;
  uint8_t index;
  assert(driver.RemoveNetwork(bytes("saved"), debug, index) == Status::kSuccess);
  assert(driver.AddOrUpdateNetwork(bytes("replacement"), bytes("password"), debug, index) ==
         Status::kSuccess);
  Callback callback;
  driver.ConnectNetwork(bytes("replacement"), &callback);
  reach_ip(callback);
  complete(2);
  assert(driver.RemoveNetwork(bytes("replacement"), debug, index) == Status::kSuccess);
  assert(threeh_wifi_prepare_complete(1, 3) == 0);
  assert(threeh_wifi_finalize() == 0);
  assert(broker.DurablePhase() == WB::Phase::Committed && !broker.CommittedState());
  assert(!threeh_wifi_can_arm()); // Hold admission through delayed materialization.
  assert(strstr(test_last_log, "no committed network"));
  fixture::now += 1001;
  driver.Tick();
  emit(WIFI_EVENT_STA_STOP);
  emit(WIFI_EVENT_STA_START);
  assert(broker.CommittedState() && !broker.CommittedState()->wifi.ssid_size);
  assert(threeh_wifi_can_arm());
}
void ScansAndValidation() {
  reset();
  chip::MutableCharSpan debug;
  uint8_t index;
  assert(driver.GetMaxNetworks() == 1 && driver.GetSupportedWiFiBandsMask() == 1);
  assert(driver.AddOrUpdateNetwork(bytes(""), bytes(""), debug, index) == Status::kOutOfRange);
  assert(driver.AddOrUpdateNetwork(bytes("other"), bytes(""), debug, index) ==
         Status::kBoundsExceeded);
  assert(driver.AddOrUpdateNetwork(bytes("saved"), bytes("short"), debug, index) ==
         Status::kOutOfRange);
  assert(driver.RemoveNetwork(bytes("other"), debug, index) == Status::kNetworkIDNotFound);
  assert(driver.ReorderNetwork(bytes("saved"), 0, debug) == Status::kSuccess);
  assert(driver.ReorderNetwork(bytes("saved"), 1, debug) == Status::kOutOfRange);
  Scan scan, other;
  driver.ScanNetworks({}, &scan);
  driver.ScanNetworks({}, &other);
  assert(other.calls == 1 && other.result == Status::kUnknownError);
  emit(WIFI_EVENT_SCAN_DONE);
  assert(scan.calls == 1 && scan.result == Status::kSuccess && fixture::clears);
  Scan timeout;
  driver.ScanNetworks(bytes("saved"), &timeout);
  fixture::now += 10001;
  driver.Tick();
  assert(timeout.calls == 1 && timeout.result == Status::kUnknownError);
  emit(WIFI_EVENT_SCAN_DONE);
  assert(timeout.calls == 1);
}
void BootAndMigration() {
  reset("candidate", false);
  fixture::legacy["wifi-ssid"] = {'o', 'l', 'd'};
  fixture::legacy["wifi-pass"] = {'p', 'r', 'i', 'o', 'r', 'k', 'e', 'y'};
  fixture::ota_pending = true;
  const auto old_keys = fixture::legacy;
  assert(threeh_wifi_boot() == 0 && fixture::legacy == old_keys);
  assert(!strcmp(reinterpret_cast<const char *>(fixture::config.sta.ssid), "old"));
  assert(!strcmp(reinterpret_cast<const char *>(fixture::config.sta.password), "priorkey"));
  assert(driver.Init(&status) == 0);
  driver.Tick();
  assert(fixture::legacy == old_keys && !threeh_wifi_can_arm());
  assert(!wifi_broker_boot_ready());
  emit(WIFI_EVENT_STA_START);
  assert(wifi_broker_boot_ready()); // Local startup, no association or IP required.
  // What the boot health check asks besides: the configured network, joined, with an address.
  assert(wifi_broker_network_configured() && !wifi_broker_station_addressed());
  fixture::associated = true;
  assert(wifi_broker_station_addressed());
  fixture::address = 0;
  assert(!wifi_broker_station_addressed());
  fixture::address = 1;
  memcpy(staged.wifi.ssid.data(), "olx", 3); // associated, but with another network
  assert(!wifi_broker_station_addressed());
  memcpy(staged.wifi.ssid.data(), "old", 3);
  fixture::associated = false;
  fixture::ota_pending = false;
  assert(!threeh_wifi_can_arm()); // Validation alone cannot skip checked cleanup.
  driver.Tick();
  assert(fixture::legacy.empty() && threeh_wifi_can_arm());
  reset("candidate", false);
  fixture::legacy["wifi-ssid"] = {'o', 'l', 'd'};
  assert(threeh_wifi_boot() != 0 && !fixture::record_present); // Half-pair must be retained.
  assert(fixture::legacy.count("wifi-ssid"));
  reset("candidate", false);
  fixture::legacy["wifi-ssid"] = {'o', 'l', 'd'};
  fixture::legacy["wifi-pass"] = {};
  assert(threeh_wifi_boot() == 0 && fixture::legacy.empty());
  assert(!strcmp(reinterpret_cast<const char *>(fixture::config.sta.ssid), "old"));
  assert(driver.Init(&status) == 0);
  emit(WIFI_EVENT_STA_START);
  // Unknown policy cannot be silently discarded during bootstrap.
  reset("saved", false);
  fixture::config.sta.rm_enabled = true;
  assert(threeh_wifi_boot() != 0 && !fixture::record_present);
  // SAE PWE: ESP-IDF 6 numbers it from "unspecified"; the journal keeps 0..2 and maps both ways.
  // A station that never stored a policy reports "both" and must start (it once refused the start).
  const struct {
    int idf;
    uint8_t journal;
    int written;
  } pwe[] = {{WPA3_SAE_PWE_BOTH, 2, WPA3_SAE_PWE_BOTH},
             {WPA3_SAE_PWE_UNSPECIFIED, 2, WPA3_SAE_PWE_BOTH},
             {WPA3_SAE_PWE_HUNT_AND_PECK, 0, WPA3_SAE_PWE_HUNT_AND_PECK},
             {WPA3_SAE_PWE_HASH_TO_ELEMENT, 1, WPA3_SAE_PWE_HASH_TO_ELEMENT}};
  for (const auto &p : pwe) {
    reset("saved", false);
    fixture::config.sta.sae_pwe_h2e = p.idf;
    assert(threeh_wifi_boot() == 0 && fixture::record_present);
    assert(staged.wifi.sae_pwe == p.journal && fixture::config.sta.sae_pwe_h2e == p.written);
  }
  reset("saved", false);
  fixture::config.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH + 1;
  assert(threeh_wifi_boot() != 0 && !fixture::record_present);
}
void ReceiptsAndReset() {
  reset();
  Callback callback;
  driver.ConnectNetwork(bytes("saved"), &callback);
  reach_ip(callback);
  assert(threeh_wifi_prepare_complete(7, 2) == 0);
  uint64_t generation = broker.Generation();
  bool preserve = true;
  assert(threeh_wifi_recover_marker(generation + 1, 7, false, &preserve) != 0);
  assert(threeh_wifi_recover_marker(generation, 8, false, &preserve) != 0);
  assert(threeh_wifi_recover_marker(generation, 7, true, &preserve) != 0);
  assert(threeh_wifi_recover_marker(generation, 7, false, &preserve) == 0 && !preserve);
  assert(threeh_wifi_decide(generation, 7, false) == 0);
  assert(threeh_wifi_recover_marker(generation, 7, false, &preserve) == 0 && preserve);
  assert(threeh_wifi_finalize() == 0);
  threeh_wifi_factory_reset();
  WB::Record decoded;
  assert(WB::Decode(fixture::record, decoded));
  assert(!decoded.candidate.wifi.ssid_size && !decoded.candidate.enrollment.cloud_enabled);
  assert((decoded.candidate.radio_country == std::array<uint8_t, 2>({'R', 'O'})));
}
// A factory reset draws a new LAN token: in the journal, which LAN and the Cloud client read,
// and in the enrollment record, which a start without a journal imports.
WB::Record stored_record() {
  WB::Record stored;
  assert(fixture::record_present && WB::Decode(fixture::record, stored));
  return stored;
}
void TokenRenewal() {
  const std::array<uint8_t, 16> old_token = []() {
    std::array<uint8_t, 16> t;
    t.fill(0x42);
    return t;
  }();
  reset("saved", false);
  fixture::factory = true;
  assert(threeh_wifi_boot() == 0 && staged.enrollment.lan_token == old_token);
  assert(driver.Init(&status) == 0);
  emit(WIFI_EVENT_STA_START);
  // Draws that are not a token are drawn again: all zero, erased flash, the old token.
  std::vector<uint8_t> fresh(16);
  for (size_t i = 0; i < fresh.size(); ++i)
    fresh[i] = static_cast<uint8_t>(0xa0 + i);
  fixture::random = {std::vector<uint8_t>(16, 0), std::vector<uint8_t>(16, 0xff),
                     std::vector<uint8_t>(16, 0x42), fresh};
  threeh_wifi_factory_reset();
  assert(fixture::random.empty());
  std::array<uint8_t, 16> token{};
  memcpy(token.data(), fresh.data(), token.size());
  const WB::Record renewed = stored_record();
  for (const WB::State *state : {&renewed.previous, &renewed.candidate}) {
    assert(state->enrollment.lan_token_present && state->enrollment.lan_token == token);
    assert(state->enrollment.lan_token != old_token &&
           WB::UsableToken(state->enrollment.lan_token));
  }
  // The record holds the same token and no account any more; DID, MAC and region stay.
  assert(fixture::xiaomi["lan_token"] == fresh);
  assert(!fixture::xiaomi.count("account_uid") && !fixture::xiaomi.count("cloud_enabled"));
  // Survives a restart: the journal is read, the new token published to LAN.
  auto journal = fixture::record;
  auto record = fixture::xiaomi;
  reset("", false);
  fixture::record = journal;
  fixture::record_present = true;
  fixture::xiaomi = record;
  fixture::factory = true;
  assert(threeh_wifi_boot() == 0 && staged.enrollment.lan_token == token);
  assert(driver.Init(&status) == 0);
  emit(WIFI_EVENT_STA_START);
  {
    XiaomiEnrollment::Snapshot published;
    assert(broker.CommittedState() && xiaomi_enrollment().Read(published) &&
           published.data.lan_token == token && !published.data.cloud_enabled);
    // LAN authenticates with the published token only: a request made with the old one is
    // refused, one made with the new one is taken.
    uint8_t packet[MIIO_PACKET_MAX];
    char plain[MIIO_JSON_MAX + 1];
    uint32_t stamp = 0;
    for (bool renewed : {false, true}) {
      const uint8_t *with = renewed ? token.data() : old_token.data();
      size_t n = miio_encode(with, 42, 1000, "{\"id\":1,\"method\":\"miIO.info\"}", packet);
      assert(n);
      assert(miio_decode(published.data.lan_token.data(), 42, packet, n, &stamp, plain) == renewed);
    }
  }
  // A start without a journal imports the record: the new token, no account.
  reset("", false);
  fixture::xiaomi = record;
  fixture::factory = true;
  assert(threeh_wifi_boot() == 0 && staged.enrollment.lan_token == token &&
         !staged.enrollment.cloud_enabled && staged.enrollment.account_uid == 0);
  assert(driver.Init(&status) == 0);
  emit(WIFI_EVENT_STA_START);
  // A second reset draws yet another token.
  journal = fixture::record;
  threeh_wifi_factory_reset();
  assert(stored_record().candidate.enrollment.lan_token != token &&
         WB::UsableToken(stored_record().candidate.enrollment.lan_token));
  // No usable draw, or a record that cannot be written: restart, nothing written to the journal.
  for (bool broken_rng : {true, false}) {
    reset("saved", false);
    fixture::factory = true;
    assert(threeh_wifi_boot() == 0);
    assert(driver.Init(&status) == 0);
    emit(WIFI_EVENT_STA_START);
    journal = fixture::record;
    record = fixture::xiaomi;
    if (broken_rng)
      fixture::random.assign(4, std::vector<uint8_t>(16, 0));
    else
      fixture::xiaomi_write_error = 7;
    bool restarted = false;
    try {
      threeh_wifi_factory_reset();
    } catch (const fixture::Restart &) {
      restarted = true;
    }
    assert(restarted && fixture::record == journal);
    assert(fixture::xiaomi == record &&
           stored_record().candidate.enrollment.lan_token == old_token);
  }
  // A unit without an enrollment record has no token to renew, and none is made.
  reset("saved");
  assert(!staged.enrollment.lan_token_present);
  threeh_wifi_factory_reset();
  assert(!stored_record().candidate.enrollment.lan_token_present && !fixture::xiaomi_writes);
}

void PrimaryLanProvision() {
  uint8_t token[16]{};
  // An existing primary token is returned even without a Cloud account. No rotation or Cloud
  // activation occurs, and a repeated command does not write storage.
  reset("saved", false);
  fixture::factory = true;
  fixture::xiaomi["account_uid"] = std::vector<uint8_t>(8, 0);
  fixture::xiaomi["cloud_enabled"] = {0};
  assert(threeh_wifi_boot() == CHIP_NO_ERROR && driver.Init(&status) == CHIP_NO_ERROR);
  emit(WIFI_EVENT_STA_START);
  assert(write_record(staged.enrollment));
  const auto before = fixture::record;
  const auto writes = fixture::xiaomi_writes;
  assert(wifi_broker_get_or_provision_lan_token(token));
  assert(std::all_of(std::begin(token), std::end(token), [](uint8_t b) { return b == 0x42; }));
  assert(fixture::record == before && fixture::xiaomi_writes == writes &&
         !staged.enrollment.cloud_enabled);
  // An interrupted factory reset may leave the Xiaomi record one token ahead. The old journal
  // token is still what miIO accepts until the reset's journal update completes.
  fixture::xiaomi["lan_token"][0] ^= 1;
  memset(token, 0, sizeof(token));
  assert(wifi_broker_get_or_provision_lan_token(token) && token[0] == 0x42 &&
         fixture::record == before && fixture::xiaomi_writes == writes);

  reset("saved", false);
  fixture::factory = true;
  assert(threeh_wifi_boot() == CHIP_NO_ERROR && driver.Init(&status) == CHIP_NO_ERROR);
  emit(WIFI_EVENT_STA_START);
  assert(write_record(staged.enrollment));
  const auto cloud_writes = fixture::xiaomi_writes;
  assert(staged.enrollment.cloud_enabled && wifi_broker_get_or_provision_lan_token(token) &&
         token[0] == 0x42 && fixture::xiaomi_writes == cloud_writes &&
         staged.enrollment.cloud_enabled && staged.enrollment.account_uid == 42);

  // Matter-only enrollment acquires one primary LAN credential and its own DID/MAC record.
  reset("saved", false);
  fixture::factory = false;
  fixture::xiaomi.clear();
  assert(threeh_wifi_boot() == CHIP_NO_ERROR && driver.Init(&status) == CHIP_NO_ERROR);
  emit(WIFI_EVENT_STA_START);
  assert(!staged.enrollment.lan_token_present);
  fixture::fabrics = 1; // An existing Matter fabric owns the Wi-Fi, but the broker is steady.
  const std::vector<uint8_t> fresh(16, 0x73);
  fixture::random = {fresh};
  assert(wifi_broker_get_or_provision_lan_token(token));
  assert(fixture::random.empty() && std::equal(std::begin(token), std::end(token), fresh.begin()));
  assert(staged.enrollment.lan_token_present && !staged.enrollment.cloud_enabled &&
         !staged.enrollment.account_uid && fixture::xiaomi["lan_token"] == fresh &&
         fixture::xiaomi["did"].size() == 8 && fixture::xiaomi["mac"].size() == 6);
  const auto provisioned = fixture::record;
  const auto xiaomi_record = fixture::xiaomi;
  const auto provision_writes = fixture::xiaomi_writes;
  XiaomiEnrollment::Snapshot snapshot;
  assert(xiaomi_enrollment().Read(snapshot) && snapshot.data.lan_token_present &&
         snapshot.data.lan_token == staged.enrollment.lan_token);
  memset(token, 0, sizeof(token));
  assert(wifi_broker_get_or_provision_lan_token(token) && fixture::record == provisioned &&
         fixture::xiaomi_writes == provision_writes);
  reset("saved", false);
  fixture::record = provisioned;
  fixture::record_present = true;
  fixture::factory = true;
  fixture::xiaomi = xiaomi_record;
  assert(threeh_wifi_boot() == CHIP_NO_ERROR && driver.Init(&status) == CHIP_NO_ERROR);
  emit(WIFI_EVENT_STA_START);
  uint8_t reboot_token[16]{};
  assert(wifi_broker_get_or_provision_lan_token(reboot_token) &&
         !memcmp(token, reboot_token, sizeof(token)));

  // A cut after the Xiaomi record commit and before the journal commit reuses the saved token.
  reset("saved", false);
  fixture::factory = false;
  fixture::xiaomi.clear();
  assert(threeh_wifi_boot() == CHIP_NO_ERROR && driver.Init(&status) == CHIP_NO_ERROR);
  emit(WIFI_EVENT_STA_START);
  fixture::random = {std::vector<uint8_t>(16, 0x74)};
  fixture::fail_write = true;
  bool restarted = false;
  try {
    (void)wifi_broker_get_or_provision_lan_token(token);
  } catch (const fixture::Restart &) {
    restarted = true;
  }
  assert(restarted && fixture::xiaomi["lan_token"] == std::vector<uint8_t>(16, 0x74));
  const auto partial_journal = fixture::record;
  const auto partial_xiaomi = fixture::xiaomi;
  reset("saved", false);
  fixture::record = partial_journal;
  fixture::record_present = true;
  fixture::factory = true;
  fixture::xiaomi = partial_xiaomi;
  assert(threeh_wifi_boot() == CHIP_NO_ERROR && driver.Init(&status) == CHIP_NO_ERROR);
  emit(WIFI_EVENT_STA_START);
  memset(token, 0, sizeof(token));
  assert(wifi_broker_get_or_provision_lan_token(token) && token[0] == 0x74 &&
         broker.CommittedState()->enrollment.lan_token[0] == 0x74);

  // An identity mismatch or failed NVS write never returns a credential.
  fixture::xiaomi["did"][0] ^= 1;
  memset(token, 0xa5, sizeof(token));
  assert(!wifi_broker_get_or_provision_lan_token(token));
  assert(std::all_of(std::begin(token), std::end(token), [](uint8_t b) { return b == 0; }));
  reset("saved", false);
  fixture::factory = false;
  fixture::xiaomi.clear();
  assert(threeh_wifi_boot() == CHIP_NO_ERROR && driver.Init(&status) == CHIP_NO_ERROR);
  emit(WIFI_EVENT_STA_START);
  fixture::xiaomi_write_error = 7;
  assert(!wifi_broker_get_or_provision_lan_token(token) &&
         !broker.CommittedState()->enrollment.lan_token_present);
  fixture::xiaomi_write_error = 0;
  fixture::random = {std::vector<uint8_t>(16, 0)};
  assert(!wifi_broker_get_or_provision_lan_token(token) && fixture::random.empty() &&
         !broker.CommittedState()->enrollment.lan_token_present);
}
void IPv6AndStaleIP() {
  reset();
  Callback callback;
  driver.ConnectNetwork(bytes("saved"), &callback);
  emit(WIFI_EVENT_STA_STOP);
  emit(WIFI_EVENT_STA_START);
  emit(IP_EVENT_STA_GOT_IP);
  assert(callback.calls == 0); // Not associated yet.
  emit(WIFI_EVENT_STA_CONNECTED);
  chip::DeviceLayer::ChipDeviceEvent wrong;
  wrong.Platform.ESPSystemEvent.Base = IP_EVENT;
  wrong.Platform.ESPSystemEvent.Id = IP_EVENT_GOT_IP6;
  wrong.Platform.ESPSystemEvent.Data.IpGotIp6.esp_netif = nullptr;
  driver.Event(&wrong);
  assert(callback.calls == 0);
  emit(IP_EVENT_GOT_IP6);
  assert(callback.calls == 1 && callback.result == Status::kSuccess);
  emit(IP_EVENT_STA_LOST_IP);
  assert(broker.ReadyToCommit()); // IPv6 remains sufficient.
  complete();
  reset();
  Callback v4;
  driver.ConnectNetwork(bytes("saved"), &v4);
  reach_ip(v4);
  emit(IP_EVENT_STA_LOST_IP);
  assert(!broker.ReadyToCommit());
  emit(IP_EVENT_STA_GOT_IP);
  assert(broker.ReadyToCommit() && v4.calls == 1);
  complete();
}
template <class Function> void restarted(Function fn) {
  bool threw = false;
  try {
    fn();
  } catch (const fixture::Restart &) {
    threw = true;
  }
  assert(threw);
}
void FailuresAndReceiptWait() {
  reset();
  Callback callback;
  driver.ConnectNetwork(bytes("saved"), &callback);
  fixture::now = 36000;
  restarted([] { driver.Tick(); }); // Stop acknowledgement missing.
  assert(broker.DurablePhase() == WB::Phase::Prepared);
  reset();
  fixture::timer_error = 9;
  restarted([] { driver.Tick(); });
  reset();
  chip::MutableCharSpan debug;
  uint8_t index;
  fixture::fail_write = true;
  restarted(
      [&] { (void)driver.AddOrUpdateNetwork(bytes("saved"), bytes("password"), debug, index); });
  assert(broker.Blocked());
  reset();
  Scan scan;
  fixture::wifi_error = 1;
  driver.ScanNetworks({}, &scan);
  assert(scan.calls == 1 && scan.result == Status::kUnknownError);
  fixture::wifi_error = 0;
  assert(driver.ReorderNetwork(bytes("missing"), 0, debug) == Status::kNetworkIDNotFound);
  assert(driver.CommitConfiguration() == 0);
  Callback bad;
  driver.ConnectNetwork(bytes("missing"), &bad);
  assert(bad.calls == 1);
  reset("saved", false);
  fixture::factory = true;
  assert(threeh_wifi_boot() == 0);
  assert(staged.enrollment.cloud_enabled && staged.enrollment.account_uid == 42);
  fixture::marker = true;
  assert(driver.Init(&status) == 0);
  assert(fixture::starts == 0 && !broker.CommittedState());
  assert(!wifi_broker_boot_ready());
  fixture::marker = false;
  driver.Tick();
  assert(!wifi_broker_boot_ready()); // Still awaiting the real station-start event.
  emit(WIFI_EVENT_STA_START);
  assert(broker.CommittedState() && wifi_broker_boot_ready());
  reset("", false);
  assert(threeh_wifi_boot() == 0 && driver.Init(&status) == 0);
  emit(WIFI_EVENT_STA_START);
  fixture::associated = true; // Without a configured network nothing counts as joined.
  assert(wifi_broker_boot_ready() && !wifi_broker_network_configured() &&
         !wifi_broker_station_addressed());
  reset("saved", false);
  fixture::factory = true;
  fixture::factory_error = 9;
  assert(threeh_wifi_boot() != 0 && !fixture::record_present);
  // Regions (docs/XIAOMI_CLOUD.md). A record without one is the default region, and the radio
  // is given that region's country at start-up.
  reset("saved", false);
  fixture::factory = true;
  assert(threeh_wifi_boot() == 0 && !strcmp(fixture::country, "RO") && fixture::countries == 1);
  // Applying a configuration again leaves a radio that has the country alone.
  assert(driver.Init(&status) == 0);
  emit(WIFI_EVENT_STA_START);
  assert(broker.CommittedState() && fixture::countries == 1);
  assert((staged.enrollment.cloud_region == deployment_region::Code{{'d', 'e'}}));
  // A record with a region the image serves: the journal is created with it and with its radio
  // country, and the radio is given that country before anything is transmitted.
  reset("saved", false);
  fixture::factory = true;
  fixture::region_error = 0;
  fixture::region = 'u' | 's' << 8;
  assert(threeh_wifi_boot() == 0 && !strcmp(fixture::country, "US"));
  assert(staged.enrollment.cloud_enabled &&
         (staged.enrollment.cloud_region == deployment_region::Code{{'u', 's'}}) &&
         (staged.radio_country == deployment_region::Code{{'U', 'S'}}));
  assert(driver.Init(&status) == 0);
  emit(WIFI_EVENT_STA_START);
  {
    // LAN and the Cloud client are handed the region with the committed enrollment.
    XiaomiEnrollment::Snapshot published;
    assert(broker.CommittedState() && xiaomi_enrollment().Read(published) &&
           (published.data.cloud_region == deployment_region::Code{{'u', 's'}}));
  }
  {
    WB::Record stored;
    assert(fixture::record_present && WB::Decode(fixture::record, stored));
    assert((stored.candidate.enrollment.cloud_region == deployment_region::Code{{'u', 's'}}) &&
           (stored.candidate.radio_country == deployment_region::Code{{'U', 'S'}}));
  }
  // The next start takes region and country from the journal, whatever the record says by then,
  // and a Matter factory reset keeps both.
  fixture::region = 's' | 'g' << 8;
  fixture::country[0] = 0;
  {
    auto kept = fixture::record;
    reset("saved", false);
    fixture::record = kept;
    fixture::record_present = true;
  }
  fixture::factory = true;
  fixture::region_error = 0;
  fixture::region = 's' | 'g' << 8;
  assert(threeh_wifi_boot() == 0 && !strcmp(fixture::country, "US"));
  assert((staged.enrollment.cloud_region == deployment_region::Code{{'u', 's'}}));
  assert(staged.enrollment.cloud_enabled && staged.enrollment.account_uid == 42 &&
         staged.enrollment.lan_token_present);
  threeh_wifi_factory_reset();
  {
    // A factory reset takes the WLAN, the owner's account and the LAN token (TokenRenewal),
    // and keeps region and radio country.
    WB::Record stored;
    assert(WB::Decode(fixture::record, stored));
    for (const WB::State *state : {&stored.previous, &stored.candidate}) {
      assert(!state->wifi.ssid_size && !state->wifi.password_size);
      assert(!state->enrollment.cloud_enabled && state->enrollment.account_uid == 0 &&
             !state->enrollment.ble_registration_present && !state->enrollment.gmt_offset_seconds);
      assert(state->enrollment.lan_token_present &&
             state->enrollment.lan_token != staged.enrollment.lan_token);
      assert((state->enrollment.cloud_region == deployment_region::Code{{'u', 's'}}) &&
             (state->radio_country == deployment_region::Code{{'U', 'S'}}));
    }
    // The next start takes the journal: the account does not come back.
    auto kept = fixture::record;
    auto record = fixture::xiaomi;
    reset("", false);
    fixture::xiaomi = record;
    fixture::record = kept;
    fixture::record_present = true;
    fixture::factory = true;
    fixture::region_error = 0;
    fixture::region = 's' | 'g' << 8;
    assert(threeh_wifi_boot() == 0);
    assert(!staged.enrollment.cloud_enabled && staged.enrollment.account_uid == 0 &&
           staged.enrollment.lan_token_present);
  }
  // A region served under the world-safe radio setting.
  reset("saved", false);
  fixture::factory = true;
  fixture::region_error = 0;
  fixture::region = 'r' | 'u' << 8;
  assert(threeh_wifi_boot() == 0 && !strcmp(fixture::country, "01"));
  // A region the image has no host for (the mainland one, a region in capitals, an erased
  // value): Wi-Fi starts, LAN keeps its token, the Cloud client stays off, and the journal holds
  // the default region so that nothing is ever sent to a server nobody chose.
  for (uint16_t unknown : {uint16_t('c' | 'n' << 8), uint16_t('D' | 'E' << 8), uint16_t(0xffff),
                           uint16_t(0), uint16_t('e' | 'd' << 8)}) {
    reset("saved", false);
    fixture::factory = true;
    fixture::region_error = 0;
    fixture::region = unknown;
    assert(threeh_wifi_boot() == 0 && !strcmp(fixture::country, "RO"));
    assert(!staged.enrollment.cloud_enabled && staged.enrollment.lan_token_present &&
           (staged.enrollment.cloud_region == deployment_region::Code{{'d', 'e'}}));
  }
  // A region that cannot be read is a storage fault like any other field of the record.
  reset("saved", false);
  fixture::factory = true;
  fixture::region_error = 9;
  assert(threeh_wifi_boot() != 0 && !fixture::record_present);
  // The radio refuses the country, or keeps another one: no station configuration is applied.
  reset("saved", false);
  fixture::country_error = 1;
  assert(threeh_wifi_boot() != 0);
  reset("saved", false);
  fixture::factory = true;
  fixture::region_error = 0;
  fixture::region = 'u' | 's' << 8;
  fixture::country_stuck = true;
  assert(threeh_wifi_boot() != 0);
  reset("saved", false);
  fixture::legacy["wifi-ssid"] = std::vector<uint8_t>(33, 'x');
  fixture::legacy["wifi-pass"] = {};
  assert(threeh_wifi_boot() != 0);
  reset();
  assert(wifi_broker_configure());
  init(0);
  shutdown(0, chip::app::ClusterShutdownType::kPermanentRemove);
}

void RecoverJoint(uint64_t generation, uint8_t operation, bool marker, bool expected_new) {
  driver.Shutdown();
  driver.~Driver();
  new (&driver) Driver;
  broker.~Broker();
  new (&broker) WB::Broker(storage);
  boot_loaded = false;
  fixture::started = fixture::associated = false;
  fixture::marker = marker;
  fixture::fail_write = false;
  assert(xiaomi_enrollment().Pause());
  assert(threeh_wifi_boot() == 0);
  if (marker) {
    bool preserve = false;
    assert(threeh_wifi_recover_marker(generation, 1, operation == 1, &preserve) == 0);
    assert(preserve == expected_new);
  }
  assert(driver.Init(&status) == 0);
  if (marker)
    assert(!broker.CommittedState() && !threeh_wifi_can_arm());
  // Simulated successful SDK cleanup/marker deletion; not execution of FabricTable itself.
  fixture::marker = false;
  driver.Tick();
  emit(WIFI_EVENT_STA_START);
  assert(broker.CommittedState());
  assert((fixture::config.sta.password[0] != 0) == expected_new);
}
void JointDecisionCuts() {
  unsigned cases = 0;
  for (uint8_t operation : {uint8_t(1), uint8_t(2), uint8_t(3)}) {
    // Bound receipt, SDK marker/writes pending, durable decision, cleared marker,
    // compacted journal. Network-only never creates an SDK marker.
    for (unsigned cut = 0; cut < 5; ++cut) {
      reset();
      chip::MutableCharSpan debug;
      uint8_t index;
      assert(driver.AddOrUpdateNetwork(bytes("saved"), bytes("new-password"), debug, index) ==
             Status::kSuccess);
      Callback callback;
      driver.ConnectNetwork(bytes("saved"), &callback);
      reach_ip(callback);
      assert(threeh_wifi_prepare_complete(1, operation) == 0);
      uint64_t generation = broker.Generation();
      bool marker = operation != 3 && cut >= 1 && cut < 3;
      fixture::marker = marker;
      if (cut >= 2) {
        if (operation == 3)
          assert(broker.DecideCommit(WB::Owner::Matter, generation) == WB::Result::Ok);
        else
          assert(threeh_wifi_decide(generation, 1, operation == 1) == 0);
      }
      if (cut >= 4) {
        fixture::marker = false;
        assert(threeh_wifi_finalize() == 0);
      }
      RecoverJoint(generation, operation, marker, cut >= 2);
      ++cases;
    }
  }
  for (bool persisted : {false, true}) {
    reset();
    chip::MutableCharSpan debug;
    uint8_t index;
    assert(driver.AddOrUpdateNetwork(bytes("saved"), bytes("new-password"), debug, index) ==
           Status::kSuccess);
    Callback callback;
    driver.ConnectNetwork(bytes("saved"), &callback);
    reach_ip(callback);
    assert(threeh_wifi_prepare_complete(1, 1) == 0);
    uint64_t generation = broker.Generation();
    fixture::marker = true;
    fixture::fail_write = true;
    fixture::persist_on_error = persisted;
    restarted([&] { (void)threeh_wifi_decide(generation, 1, true); });
    RecoverJoint(generation, 1, true, persisted);
    ++cases;
  }
  reset();
  Callback callback;
  driver.ConnectNetwork(bytes("saved"), &callback);
  reach_ip(callback);
  assert(threeh_wifi_prepare_complete(1, 1) == 0);
  fixture::marker = true;
  assert(threeh_wifi_decide(broker.Generation(), 1, true) == 0);
  restarted([] { (void)threeh_wifi_finalize(); }); // Never compact before marker release.
  assert(broker.DurablePhase() == WB::Phase::Committed &&
         broker.Operation() == WB::FabricOperation::Add);
  assert(cases == 17);
  puts("Joint receipt: 15 boundary recoveries and 2 uncertain decisions pass (SDK storage "
       "simulated)");
}
void FullStorage() {
  // A fabric is neither added nor updated when Matter's storage has no room for the commit:
  // the request fails before the broker binds the operation, so nothing is left to recover and
  // the armed fail-safe reverts the pending operation. A network-only change is not held back.
  for (uint8_t operation : {uint8_t{1}, uint8_t{2}}) {
    reset();
    chip::MutableCharSpan debug;
    uint8_t index;
    assert(driver.AddOrUpdateNetwork(bytes("saved"), bytes("new-password"), debug, index) ==
           Status::kSuccess);
    Callback callback;
    driver.ConnectNetwork(bytes("saved"), &callback);
    reach_ip(callback);
    uint64_t generation = broker.Generation();
    auto phase = broker.DurablePhase();
    fixture::storage_room = false;
    assert(threeh_wifi_prepare_complete(1, operation) == CHIP_ERROR_NO_MEMORY);
    assert(broker.Operation() == WB::FabricOperation::None && broker.Generation() == generation &&
           broker.DurablePhase() == phase && !threeh_wifi_generation(1, operation == 1));
    // Room again (a fabric was removed): the same request goes through.
    fixture::storage_room = true;
    complete(operation);
  }
  reset();
  fixture::storage_room = false;
  chip::MutableCharSpan debug;
  uint8_t index;
  assert(driver.AddOrUpdateNetwork(bytes("saved"), bytes("new-password"), debug, index) ==
         Status::kSuccess);
  Callback callback;
  driver.ConnectNetwork(bytes("saved"), &callback);
  reach_ip(callback);
  complete(3);
  puts("Full Matter storage: fabric add and update refused before the commit, network change kept");
}
// Xiaomi's set-up over Bluetooth LE (main/xiaomi_ble_net.h): a candidate from the phone, run
// by the broker like Matter's and committed when the station has an address.
xiaomi_ble_net_candidate_t xiaomi_candidate(const char *ssid, const char *password,
                                            const char *region = "de") {
  xiaomi_ble_net_candidate_t c{};
  c.account = 0x0102030405060708ull;
  c.gmt_offset = 7200;
  strcpy(c.ssid, ssid);
  strcpy(c.password, password);
  strcpy(c.region, region);
  return c;
}
const uint8_t registration[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
// Hands the candidate over and runs the queued work, as the CHIP task would.
void xiaomi_start(const xiaomi_ble_net_candidate_t &c) {
  threeh_wifi_xiaomi_start(&c, registration);
  assert(threeh_wifi_xiaomi_status() == XIAOMI_BLE_NET_STATUS_STARTED);
  assert(fixture::work);
  auto *work = fixture::work;
  fixture::work = nullptr;
  work(0);
}
void XiaomiSetup() {
  reset("", false);
  fixture::factory = true; // An enrollment record, with its LAN token.
  assert(threeh_wifi_boot() == 0 && driver.Init(&status) == 0);
  emit(WIFI_EVENT_STA_START);
  assert(!broker.CommittedState()->enrollment.ble_registration_present);
  // The LAN token goes through the set-up unchanged (docs/MIIO_LAN.md, "The token across
  // provisioning and reset").
  const auto token = broker.CommittedState()->enrollment.lan_token;
  assert(broker.CommittedState()->enrollment.lan_token_present);
  auto c = xiaomi_candidate("home", "secret-pw");
  xiaomi_start(c);
  assert(broker.CurrentOwner() == WB::Owner::Xiaomi && fixture::stops == 1);
  emit(WIFI_EVENT_STA_STOP);
  emit(WIFI_EVENT_STA_START);
  chip::MutableCharSpan debug;
  uint8_t index;
  // Matter waits for the set-up's end.
  assert(driver.AddOrUpdateNetwork(bytes("home"), bytes("password"), debug, index) ==
         Status::kUnknownError);
  Scan scan;
  driver.ScanNetworks(chip::ByteSpan(), &scan);
  assert(scan.calls == 1 && scan.result == Status::kUnknownError);
  assert(threeh_wifi_prepare_complete(1, 1) != 0);
  assert(driver.RevertConfiguration() == 0 && broker.CurrentOwner() == WB::Owner::Xiaomi);
  Callback connect;
  driver.ConnectNetwork(bytes("home"), &connect);
  assert(connect.calls == 1 && connect.result == Status::kUnknownError);
  assert(!strcmp(reinterpret_cast<const char *>(fixture::config.sta.ssid), "home"));
  emit(WIFI_EVENT_STA_DISCONNECTED, WIFI_REASON_NO_AP_FOUND); // Tried again.
  assert(broker.CurrentOwner() == WB::Owner::Xiaomi);
  emit(WIFI_EVENT_STA_CONNECTED);
  assert(threeh_wifi_xiaomi_status() == XIAOMI_BLE_NET_STATUS_STARTED); // Not without an address.
  assert(!broker.CommittedState() || !broker.CommittedState()->wifi.ssid_size);
  emit(IP_EVENT_STA_GOT_IP);
  assert(threeh_wifi_xiaomi_status() == XIAOMI_BLE_NET_STATUS_ADDRESSED);
  assert(broker.CurrentOwner() == WB::Owner::None);
  const auto &committed = *broker.CommittedState();
  assert(committed.wifi.ssid_size == 4 && committed.wifi.password_size == 9);
  assert(committed.enrollment.account_uid == 0x0102030405060708ull);
  assert(committed.enrollment.cloud_enabled && committed.enrollment.gmt_offset_seconds == 7200);
  assert(committed.enrollment.lan_token_present && committed.enrollment.lan_token == token);
  assert(committed.enrollment.ble_registration_present &&
         !memcmp(committed.enrollment.ble_registration.data(), registration, 12));
  XiaomiEnrollment::Snapshot snapshot;
  assert(xiaomi_enrollment().Read(snapshot) && snapshot.data.account_uid == c.account);
  assert(snapshot.data.ble_registration_present);
  // A configured unit takes no second set-up, without a word to the phone.
  unsigned stops = fixture::stops;
  xiaomi_start(xiaomi_candidate("else", "secret-pw"));
  assert(threeh_wifi_xiaomi_status() == XIAOMI_BLE_NET_STATUS_IDLE && fixture::stops == stops);
  assert(broker.CommittedState()->wifi.ssid_size == 4);
  // The Cloud's unbind: the account goes; the network and the token stay.
  assert(wifi_broker_forget_account());
  const auto &unbound = *broker.CommittedState();
  assert(unbound.wifi.ssid_size == 4 && unbound.enrollment.lan_token == token);
  assert(!unbound.enrollment.account_uid && !unbound.enrollment.cloud_enabled &&
         !unbound.enrollment.ble_registration_present && !unbound.enrollment.gmt_offset_seconds);
  // Published by the restart that follows, not before: the session still answers.
  assert(xiaomi_enrollment().Read(snapshot) && snapshot.data.account_uid == c.account);
  // Bound again over the LAN: the account and its region, nothing else. For the next start too.
  assert(wifi_broker_set_account(77, "de", 3600) == WIFI_BROKER_ACCOUNT_SET);
  const auto &bound = *broker.CommittedState();
  assert(bound.wifi.ssid_size == 4 && bound.enrollment.lan_token == token);
  assert(bound.enrollment.account_uid == 77 && bound.enrollment.cloud_enabled &&
         bound.enrollment.gmt_offset_seconds == 3600);
  assert(wifi_broker_set_account(78, "zz", 0) == WIFI_BROKER_ACCOUNT_REGION);
  fixture::schedule_work_error = 1;
  assert(wifi_broker_set_account(78, "de", 0) == WIFI_BROKER_ACCOUNT_BUSY);
  fixture::schedule_work_error = 0;
  assert(broker.CommittedState()->enrollment.account_uid == 77);
  // Not during a transaction, and not when the CHIP task cannot take it.
  xiaomi_start(xiaomi_candidate("else", "secret-pw"));
  fixture::schedule_work_error = 1;
  assert(!wifi_broker_forget_account());
  fixture::schedule_work_error = 0;
}
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
void FabricEvent(bool committed, unsigned count) {
  fixture::fabrics = count;
  wifi_broker_rvc_fabrics_changed(committed, count);
}
// Preserve only durable data, with a stale SDK station to catch accidental re-imports.
void FabricBoot(unsigned count) {
  const auto saved = fixture::record;
  const auto nvs = fixture::xiaomi;
  const bool factory = fixture::factory;
  reset("stale", false);
  fixture::record = saved;
  fixture::record_present = true;
  fixture::factory = factory;
  fixture::xiaomi = nvs;
  fixture::fabrics = count;
  assert(threeh_wifi_boot() == 0 && driver.Init(&status) == 0);
  emit(WIFI_EVENT_STA_START);
  if (staged.wifi.ssid_size)
    emit(WIFI_EVENT_STA_CONNECTED);
  if (count)
    FabricEvent(true, count); // Snapshot of committed fabrics at boot.
  driver.Tick();
  assert(!fixture::restart_requests);
}
void CheckForgotten(WB::State expected) {
  assert(fixture::restarts == 1);
  expected.wifi = WB::Wifi{};
  const auto record = stored_record();
  assert(record.phase == WB::Phase::Steady && record.owner == WB::Owner::None);
  assert(WB::Equal(record.previous, expected) && WB::Equal(record.candidate, expected));
  FabricBoot(0);
  assert(WB::Equal(*broker.CommittedState(), expected));
  assert(!fixture::config.sta.ssid[0] && !fixture::config.sta.password[0]);
  assert(ble_boot_network == 0 && rvc_softap::active);
}
void LastFabric() {
  reset();
  const auto saved = fixture::record;
  driver.Tick(); // Zero at boot is not a removal.
  assert(!fixture::restart_requests && fixture::record == saved);
  fixture::fabrics = 1; // Provisional fabric rolled back without a commit.
  fixture::failsafe = true;
  driver.Tick();
  fixture::failsafe = false;
  FabricEvent(false, 0);
  driver.Tick();
  assert(!fixture::restart_requests && fixture::record == saved);

  FabricBoot(2);
  FabricEvent(false, 1);
  driver.Tick();
  assert(!fixture::restart_requests && fixture::record == saved);
  const auto state = *broker.CommittedState();
  assert(!state.enrollment.lan_token_present && state.wifi.ssid_size);
  FabricEvent(false, 0);
  assert(!fixture::restart_requests && fixture::record == saved); // Deferred to Tick.
  driver.Tick();
  CheckForgotten(state);

  for (bool *blocked : {&fixture::failsafe, &fixture::fail_cleanup, &fixture::ota_pending}) {
    reset();
    FabricEvent(true, 1);
    const auto before = fixture::record;
    *blocked = true;
    FabricEvent(false, 0);
    driver.Tick();
    assert(!fixture::restart_requests && fixture::record == before);
    *blocked = false;
    driver.Tick();
    CheckForgotten(state);
  }
  // If a new administrator commits before the pending removal can run, keep the network.
  reset();
  FabricEvent(true, 1);
  fixture::failsafe = true;
  FabricEvent(false, 0);
  driver.Tick();
  FabricEvent(true, 1);
  fixture::failsafe = false;
  driver.Tick();
  assert(!fixture::restart_requests && fixture::record == saved);
  puts("PASS last committed fabric: boot zero, rollback, 2 to 1, 1 to 0, fail-safe and OTA");
}
void CheckIndependentLanAccess() {
  const auto state = *broker.CommittedState();
  const auto &e = state.enrollment;
  assert(state.wifi.ssid_size && e.lan_token_present && !e.account_uid && !e.cloud_enabled &&
         !e.ble_registration_present && !fixture::xiaomi.count("lan_private"));
  // Reading an existing credential, including one needing identity backfill, must not mark it
  // as a new, device-only credential.
  uint8_t response[16]{};
  assert(wifi_broker_get_or_provision_lan_token(response));
  assert(std::equal(std::begin(response), std::end(response), e.lan_token.begin()));
  assert(!fixture::xiaomi.count("lan_private"));
  FabricBoot(1);
  const auto before = fixture::record;
  FabricEvent(false, 0);
  driver.Tick();
  assert(!fixture::lan_answered && !fixture::restart_requests && fixture::record == before);
  FabricBoot(0);
  assert(WB::Equal(*broker.CommittedState(), state) && !rvc_softap::active);
}
void LastFabricLocalToken() {
  for (bool reboot : {true, false}) {
    reset();
    FabricEvent(true, 1);
    assert(!staged.enrollment.lan_token_present && !staged.enrollment.account_uid);
    const std::vector<uint8_t> fresh(16, 0x73);
    fixture::random = {fresh};
    uint8_t response[16]{};
    assert(wifi_broker_get_or_provision_lan_token(response));
    const auto state = *broker.CommittedState();
    assert(state.wifi.ssid_size && state.enrollment.lan_token_present &&
           std::equal(fresh.begin(), fresh.end(), state.enrollment.lan_token.begin()));

    // The broker committed, but the Matter response never reached the administrator.
    if (reboot)
      FabricBoot(1);
    assert(!fixture::lan_answered);
    FabricEvent(false, 0);
    driver.Tick();
    CheckForgotten(state);
    assert(fixture::xiaomi.at("lan_token") == fresh &&
           fixture::xiaomi.at("lan_private") == std::vector<uint8_t>{1});
  }

  reset();
  FabricEvent(true, 1);
  uint8_t response[16]{};
  assert(wifi_broker_get_or_provision_lan_token(response));
  assert(fixture::xiaomi.at("lan_private") == std::vector<uint8_t>{1});
  fixture::lan_answered = true;
  driver.Tick();
  assert(!fixture::xiaomi.count("lan_private"));
  CheckIndependentLanAccess();
  puts("PASS local LAN provisioning: lost reply before and after restart, durable LAN proof");
}
void LastFabricEnrollment() {
  // Any independent owner is enough, even with the Cloud switch off.
  enum class Evidence { Account, Registration, Token, InterruptedReset };
  for (auto kind :
       {Evidence::Account, Evidence::Registration, Evidence::Token, Evidence::InterruptedReset}) {
    reset("saved", false);
    fixture::factory = true;
    fixture::xiaomi.erase("cloud_enabled");
    if (kind != Evidence::Account)
      fixture::xiaomi.erase("account_uid");
    if (kind == Evidence::Account || kind == Evidence::Registration)
      fixture::xiaomi.erase("lan_token");
    assert(threeh_wifi_boot() == 0 && driver.Init(&status) == 0);
    emit(WIFI_EVENT_STA_START);
    if (kind == Evidence::Registration) { // BLE registration exists only in the journal.
      auto record = stored_record();
      record.candidate.enrollment.ble_registration_present = true;
      record.candidate.enrollment.ble_registration.fill(7);
      record.previous = record.candidate;
      assert(WB::Encode(record, fixture::record));
    } else if (kind == Evidence::InterruptedReset) {
      // Power cut after writing the new NVS token and marker, before replacing the journal.
      const auto journal = fixture::record;
      const auto token = fixture::xiaomi.at("lan_token");
      threeh_wifi_factory_reset();
      fixture::record = journal;
      assert(fixture::xiaomi.at("lan_private") == std::vector<uint8_t>{1});
      assert(fixture::xiaomi.at("lan_token") != token);
    }
    FabricBoot(1);
    if (kind == Evidence::Token) {
      CheckIndependentLanAccess();
      continue;
    }
    const auto before = fixture::record;
    FabricEvent(false, 0);
    driver.Tick();
    assert(!fixture::restart_requests && fixture::record == before);
    FabricBoot(0);
    assert(staged.wifi.ssid_size == 5 && !rvc_softap::active);
  }
  puts("PASS last fabric retains Wi-Fi for UID, BLE, explicit token and interrupted reset");
}
void MatterAfterReset() {
  reset("saved", false);
  fixture::factory = true;
  assert(threeh_wifi_boot() == 0 && driver.Init(&status) == 0);
  emit(WIFI_EVENT_STA_START);
  threeh_wifi_factory_reset();
  assert(fixture::xiaomi.at("lan_private") == std::vector<uint8_t>{1});
  FabricBoot(0);
  assert(rvc_softap::active && !staged.wifi.ssid_size);
  chip::MutableCharSpan debug;
  uint8_t index;
  assert(driver.AddOrUpdateNetwork(bytes("lab"), bytes("lab-only"), debug, index) ==
         Status::kSuccess);
  Callback cb;
  driver.ConnectNetwork(bytes("lab"), &cb);
  reach_ip(cb);
  complete(1);
  FabricEvent(true, 1);
  driver.Tick();
  assert(fixture::xiaomi.at("lan_private") == std::vector<uint8_t>{1});
  assert(staged.enrollment.lan_token_present && !staged.enrollment.account_uid &&
         !staged.enrollment.ble_registration_present && staged.wifi.password_size == 8);
}
void LastFabricPrivateToken() {
  MatterAfterReset();
  const auto state = *broker.CommittedState();
  fixture::restart_busy = true;
  FabricEvent(false, 0);
  driver.Tick();
  assert(fixture::restart_requests == 1 && !fixture::restarts && !threeh_wifi_can_arm());
  const auto pending = fixture::record;
  assert(!stored_record().candidate.wifi.ssid_size);
  assert(wifi_broker_rvc_restart_pending());
  const unsigned connects = fixture::connects;
  fixture::associated = false;
  fixture::now += 100000;
  fixture::restart_busy = false;
  driver.Tick();
  driver.Tick(); // A queued restart must not be submitted twice.
  assert(fixture::restart_requests == 2 && fixture::record == pending);
  assert(fixture::connects == connects && wifi_broker_rvc_restart_pending());
  CheckForgotten(state);
  assert(!wifi_broker_rvc_restart_pending());
  assert(fixture::xiaomi.at("lan_private") == std::vector<uint8_t>{1});

  MatterAfterReset();
  fixture::lan_answered = true;
  driver.Tick();
  assert(!fixture::xiaomi.count("lan_private"));
  FabricBoot(1); // The LAN confirmation survives a boot with no new LAN traffic.
  const auto before = fixture::record;
  FabricEvent(false, 0);
  driver.Tick();
  assert(!fixture::restart_requests && fixture::record == before);
  FabricBoot(0);
  assert(staged.wifi.password_size == 8 && !rvc_softap::active);
  MatterAfterReset();
  const auto before_error = *broker.CommittedState();
  fixture::xiaomi_write_error = 7;
  fixture::lan_answered = true;
  FabricEvent(false, 0);
  driver.Tick();
  assert(fixture::xiaomi.count("lan_private") && !fixture::restart_requests);
  assert(WB::Equal(*broker.CommittedState(), before_error));
  fixture::xiaomi_write_error = 0;
  puts("PASS reset, Matter first, private LAN token, restart retry and durable LAN confirmation");
}
#endif
#ifdef RVC_SOFTAP_OWNER
void OwnerRadioClose() {
  namespace AP = rvc_softap;
  assert(AP::active);
  const auto generation = broker.Generation();
  const auto record = fixture::record;
  const auto writes = journal_writes, enrollment_writes = fixture::xiaomi_writes;
  const auto starts = fixture::starts, stops = fixture::stops;
  driver.Tick();
  assert(!AP::owner::Active());
  assert(!AP::active && !fixture::started && fixture::stops == stops + 1);
  driver.Tick(); // No restart before the stop acknowledgement.
  assert(fixture::starts == starts && fixture::stops == stops + 1);
  emit(WIFI_EVENT_STA_STOP);
  emit(WIFI_EVENT_STA_START);
  driver.Tick();
  assert(!AP::active && fixture::started && fixture::starts == starts + 1);
  assert(broker.Generation() == generation && broker.CurrentOwner() == WB::Owner::None);
  assert(broker.CommittedState() && !broker.CommittedState()->wifi.ssid_size);
  assert(fixture::record == record && journal_writes == writes &&
         fixture::xiaomi_writes == enrollment_writes);
}

void OwnerReset() {
  namespace AP = rvc_softap;
  namespace Owner = AP::owner;
  reset("saved");
  driver.Tick();
  assert(!AP::active && !Owner::Active() && fixture::started && fixture::stops == 0);
  threeh_wifi_factory_reset();
  const auto journal = fixture::record;
  const auto restart = [&](unsigned fabrics, bool failsafe) {
    reset("", false);
    fixture::record = journal;
    fixture::record_present = true;
    fixture::fabrics = fabrics;
    fixture::failsafe = failsafe;
    assert(threeh_wifi_boot() == 0 && driver.Init(&status) == 0);
    emit(WIFI_EVENT_STA_START);
    driver.Tick();
    assert(!staged.wifi.ssid_size && fixture::started && !fixture::stops);
  };
  restart(1, false);
  assert(!AP::active && !Owner::Active());
  restart(0, true);
  assert(!AP::active && !Owner::Active());
  restart(0, false);
  assert(AP::active && Owner::Active());
  fixture::now += Owner::duration_ms;
  OwnerRadioClose();
  driver.Tick();
  assert(!AP::active && !Owner::Active() && fixture::stops == 1);
  restart(0, false);
  assert(AP::active && Owner::Active());
  puts("PASS automatic AP after reset, saved/fabric/fail-safe exclusions, expiry until reboot");
}
#endif
#ifdef RVC_SOFTAP
void SoftAPSetup() {
  namespace AP = rvc_softap;
  const auto offer = [] {
    assert(AP::active);
    AP::input = {};
    auto &w = AP::input.wifi;
    w.ssid_size = 4;
    memcpy(w.ssid.data(), "test", 4);
    w.password_size = 8;
    memcpy(w.password.data(), "lab-only", 8);
    AP::input.account = 1;
    AP::input.gmt_offset_seconds = 7200;
    AP::input.region = {{'u', 's'}};
    AP::ready = true;
  };
  reset("saved");
  assert(!AP::active);
  reset("", false);
  fixture::factory = true; // An existing owner, even without Wi-Fi.
  assert(threeh_wifi_boot() == 0 && driver.Init(&status) == 0);
  emit(WIFI_EVENT_STA_START);
  assert(!AP::active);
  const auto empty_profile = [] {
    reset("", false);
    fixture::factory = true;
    fixture::xiaomi["account_uid"].assign(8, 0);
    fixture::xiaomi["cloud_enabled"] = {0};
    fixture::xiaomi["lan_private"] = {1};
    assert(threeh_wifi_boot() == 0 && driver.Init(&status) == 0);
    emit(WIFI_EVENT_STA_START);
  };
  empty_profile();
  assert(fixture::stops == 0);
#ifdef RVC_SOFTAP_OWNER
  assert(AP::owner::Active());
#endif
  const auto original = *broker.CommittedState();
  assert(original.enrollment.lan_token_present && AP::active);
  for (int bad = 0; bad != 7; ++bad) {
    offer();
    switch (bad) {
    case 0:
      AP::input.account = 0;
      break;
    case 1:
      AP::input.region = {{'x', 'x'}};
      break;
    case 2:
      AP::input.gmt_offset_seconds = 15 * 3600;
      break;
    case 3:
      AP::input.wifi.password_size = 1;
      break;
    case 4:
      fixture::failsafe = true;
      break;
    case 5:
      fixture::ota_pending = true;
      break;
    case 6:
      fixture::fabrics = 1;
      break;
    }
    const auto stops = fixture::stops;
    AP::last = AP::Outcome::Staged;
#ifdef RVC_SOFTAP_OWNER
    if (fixture::failsafe || fixture::ota_pending || fixture::fabrics) {
      // Loss of eligibility closes the window before the queued offer can be consumed.
      OwnerRadioClose();
      assert(!AP::ready && !AP::input.account);
      fixture::failsafe = fixture::ota_pending = false;
      fixture::fabrics = 0;
      driver.Tick();
      assert(!AP::active && !AP::owner::Active() && fixture::started &&
             fixture::stops == stops + 1);
      empty_profile(); // Only a fresh broker initialization opens the next window.
      assert(AP::active && !AP::ready && WB::Equal(*broker.CommittedState(), original));
      continue;
    }
#endif
    driver.Tick();
    assert(AP::last == AP::Outcome::Refused && AP::active && !AP::ready);
    assert(fixture::stops == stops && WB::Equal(*broker.CommittedState(), original));
    fixture::failsafe = fixture::ota_pending = false;
    fixture::fabrics = 0;
  }
#ifdef RVC_SOFTAP_OWNER
  puts("PASS owner SoftAP stays closed after eligibility returns until broker restart");
#endif
  // An immediate connection error will never deliver a station-disconnect event.
  offer();
  driver.Tick();
  assert(AP::last == AP::Outcome::Staged && !AP::active);
  emit(WIFI_EVENT_STA_STOP);
  fixture::connect_error = ESP_ERR_INVALID_ARG;
  emit(WIFI_EVENT_STA_START);
  fixture::connect_error = 0;
  assert(AP::last == AP::Outcome::RolledBack);
  emit(WIFI_EVENT_STA_STOP);
  emit(WIFI_EVENT_STA_START);
  assert(AP::active && broker.CurrentOwner() == WB::Owner::None);
  assert(WB::Equal(*broker.CommittedState(), original));
  puts("PASS SoftAP returns after immediate station connect failure");
  for (int attempt = 0; attempt < 2; ++attempt) {
    offer();
    driver.Tick();
    assert(AP::last == AP::Outcome::Staged && !AP::active);
    assert(broker.CurrentOwner() == WB::Owner::Xiaomi);
    emit(WIFI_EVENT_STA_STOP);
    emit(WIFI_EVENT_STA_START);
    assert(!AP::active);
    if (!attempt) {
      emit(WIFI_EVENT_STA_DISCONNECTED, WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT);
      assert(AP::last == AP::Outcome::RolledBack);
      emit(WIFI_EVENT_STA_STOP);
      emit(WIFI_EVENT_STA_START);
      assert(AP::active && WB::Equal(*broker.CommittedState(), original));
    }
  }
  emit(WIFI_EVENT_STA_CONNECTED);
  assert(AP::last == AP::Outcome::Staged && broker.CurrentOwner() == WB::Owner::Xiaomi);
  assert(fixture::xiaomi.at("lan_private") == std::vector<uint8_t>{1});
  emit(IP_EVENT_STA_GOT_IP);
  assert(AP::last == AP::Outcome::Committed && !AP::active);
  assert(!fixture::xiaomi.count("lan_private"));
#ifdef RVC_SOFTAP_OWNER
  assert(!AP::owner::Active());
  puts("PASS owner SoftAP survives rollback and clears on station commit");
#endif
  const auto state = *broker.CommittedState();
  assert(state.wifi.ssid_size == 4 && state.enrollment.account_uid == 1);
  assert(!memcmp(state.wifi.ssid.data(), "test", 4) && state.wifi.password_size == 8 &&
         !memcmp(state.wifi.password.data(), "lab-only", 8));
  assert(state.enrollment.gmt_offset_seconds == 7200 && state.enrollment.cloud_enabled);
  assert(state.enrollment.lan_token == original.enrollment.lan_token);
  assert(!state.enrollment.ble_registration_present);
  assert(state.radio_country == deployment_region::Code({'U', 'S'}));
  assert(state.enrollment.cloud_region == deployment_region::Code({'u', 's'}));
  puts("PASS SoftAP broker: busy and invalid refusals, rollback, account and WLAN committed "
       "together at IP, LAN identity retained, no BLE registration");

  // Submit the same network and account by BLE, starting with the same empty profile.
  empty_profile();
  assert(WB::Equal(*broker.CommittedState(), original));
  auto ble = xiaomi_candidate("test", "lab-only", "us");
  ble.account = 1;
  xiaomi_start(ble);
  emit(WIFI_EVENT_STA_STOP);
  emit(WIFI_EVENT_STA_START);
  emit(WIFI_EVENT_STA_CONNECTED);
  assert(broker.CurrentOwner() == WB::Owner::Xiaomi);
  emit(IP_EVENT_STA_GOT_IP);
  auto expected = state;
  expected.enrollment.ble_registration_present = true;
  memcpy(expected.enrollment.ble_registration.data(), registration, sizeof(registration));
  assert(WB::Equal(*broker.CommittedState(), expected));
  assert(!fixture::xiaomi.count("lan_private"));
  puts("PASS BLE and SoftAP commit identical WLAN, account, region and unchanged LAN token "
       "with registration only on BLE");
}
#endif

void XiaomiFailures() {
  // The access point refuses the key: back to no network, and the account not taken.
  reset("");
  xiaomi_start(xiaomi_candidate("home", "wrong-key"));
  emit(WIFI_EVENT_STA_STOP);
  emit(WIFI_EVENT_STA_START);
  emit(WIFI_EVENT_STA_DISCONNECTED, WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT);
  assert(threeh_wifi_xiaomi_status() == XIAOMI_BLE_NET_STATUS_BAD_PASSWORD);
  emit(WIFI_EVENT_STA_STOP);
  emit(WIFI_EVENT_STA_START);
  assert(broker.CurrentOwner() == WB::Owner::None && fixture::config.sta.ssid[0] == 0);
  assert(!broker.CommittedState()->wifi.ssid_size &&
         broker.CommittedState()->enrollment.account_uid == 0 &&
         !broker.CommittedState()->enrollment.ble_registration_present);
  // Nothing within the time: the same, with the other status.
  xiaomi_start(xiaomi_candidate("home", "secret-pw"));
  emit(WIFI_EVENT_STA_STOP);
  emit(WIFI_EVENT_STA_START);
  fixture::now += 36000;
  driver.Tick();
  assert(threeh_wifi_xiaomi_status() == XIAOMI_BLE_NET_STATUS_FAILED);
  emit(IP_EVENT_STA_GOT_IP); // Too late.
  emit(WIFI_EVENT_STA_STOP);
  emit(WIFI_EVENT_STA_START);
  assert(!broker.CommittedState()->wifi.ssid_size && broker.CurrentOwner() == WB::Owner::None);
  // The phone cancels: back, and nothing said.
  xiaomi_start(xiaomi_candidate("home", "secret-pw"));
  threeh_wifi_xiaomi_cancel();
  fixture::work(0);
  assert(threeh_wifi_xiaomi_status() == XIAOMI_BLE_NET_STATUS_IDLE);
  emit(WIFI_EVENT_STA_STOP);
  emit(WIFI_EVENT_STA_START);
  assert(!broker.CommittedState()->wifi.ssid_size && broker.CurrentOwner() == WB::Owner::None);
  threeh_wifi_xiaomi_cancel(); // Nothing to cancel.
  fixture::work(0);
  // No SSID.
  xiaomi_start(xiaomi_candidate("", "secret-pw"));
  assert(threeh_wifi_xiaomi_status() == XIAOMI_BLE_NET_STATUS_BAD_SSID);
  // A fabric, an armed fail-safe: refused.
  fixture::fabrics = 1;
  xiaomi_start(xiaomi_candidate("home", "secret-pw"));
  assert(threeh_wifi_xiaomi_status() == XIAOMI_BLE_NET_STATUS_IDLE);
  fixture::fabrics = 0;
  fixture::failsafe = true;
  xiaomi_start(xiaomi_candidate("home", "secret-pw"));
  assert(threeh_wifi_xiaomi_status() == XIAOMI_BLE_NET_STATUS_IDLE);
  fixture::failsafe = false;
  // One request at a time; one the CHIP task cannot take is dropped.
  auto c = xiaomi_candidate("home", "secret-pw");
  threeh_wifi_xiaomi_start(&c, registration);
  fixture::work = nullptr;
  threeh_wifi_xiaomi_start(&c, registration);
  assert(!fixture::work);
  xiaomi_queued.store(false);
  fixture::schedule_work_error = 1;
  threeh_wifi_xiaomi_start(&c, registration);
  assert(threeh_wifi_xiaomi_status() == XIAOMI_BLE_NET_STATUS_IDLE && !xiaomi_queued.load());
  fixture::schedule_work_error = 0;
  // Both absent and unknown BLE regions keep the unit's non-default radio policy.
  // Only an explicitly unknown region turns off the Cloud.
  for (const char *region : {"", "xx"}) {
    reset("", false);
    fixture::factory = true;
    fixture::region_error = 0;
    fixture::region = 'u' | 's' << 8;
    assert(threeh_wifi_boot() == 0 && driver.Init(&status) == 0);
    emit(WIFI_EVENT_STA_START);
    xiaomi_start(xiaomi_candidate("home", "secret-pw", region));
    emit(WIFI_EVENT_STA_STOP);
    emit(WIFI_EVENT_STA_START);
    emit(WIFI_EVENT_STA_CONNECTED);
    emit(IP_EVENT_STA_GOT_IP);
    const auto &state = *broker.CommittedState();
    assert(state.wifi.ssid_size == 4 && state.enrollment.cloud_enabled == (*region == 0));
    assert(state.enrollment.cloud_region == deployment_region::Code({'u', 's'}) &&
           state.radio_country == deployment_region::Code({'U', 'S'}));
  }
  reset("");
  xiaomi_start(xiaomi_candidate("home", "secret-pw", "us"));
  emit(WIFI_EVENT_STA_STOP);
  emit(WIFI_EVENT_STA_START);
  emit(WIFI_EVENT_STA_CONNECTED);
  emit(IP_EVENT_STA_GOT_IP);
  assert(broker.CommittedState()->enrollment.cloud_region[0] == 'u' &&
         broker.CommittedState()->radio_country[0] == 'U');
  puts("Xiaomi set-up: committed with an address, rolled back on a refused key, a timeout or a "
       "cancel, refused on a configured or commissioned unit");
}
// A stock unit's `minvs`, as the stock firmware writes it; every value is made up.
extern "C" const uint8_t *stub_minvs;
extern "C" uint8_t *stub_minvs_writable;
std::vector<uint8_t> minvs;
void stock(const char *name, const std::string &value, uint8_t flags = 0xFF) {
  size_t n = strlen(name);
  std::vector<uint8_t> h(16, 0xFF);
  h[0] = 0x55, h[1] = 0xAA;
  h[8] = uint8_t(value.size()), h[9] = uint8_t(value.size() >> 8), h[10] = 1, h[12] = uint8_t(n);
  uint32_t crc = stock_records_crc(0, reinterpret_cast<const uint8_t *>(name), n);
  crc = stock_records_crc(crc, reinterpret_cast<const uint8_t *>(value.data()), value.size());
  crc = stock_records_crc(crc, h.data(), 16);
  for (int i = 0; i < 4; ++i)
    h[4 + i] = uint8_t(crc >> (8 * i));
  h[2] = flags;
  minvs.insert(minvs.end(), h.begin(), h.end());
  minvs.insert(minvs.end(), name, name + n);
  minvs.insert(minvs.end(), value.begin(), value.end());
}
bool identity_valid = true;
int record_error = 0;
void stock_boot() {
  std::vector<uint8_t> image(minvs);
  image.resize(STOCK_RECORDS_BYTES, 0xFF);
  stub_minvs = image.data();
  reset("", false);
  fixture::factory = false; // no provisioned enrollment record
  fixture::xiaomi.clear();
  fixture::identity = identity_valid;
  fixture::xiaomi_write_error = record_error;
  assert(threeh_wifi_boot() == 0 && driver.Init(&status) == 0);
  stub_minvs = nullptr;
}
const char *const Token = "00112233445566778899aabbccddeeff";
void StockMigration() {
  // A bound stock unit: token, account, region, offset, Bluetooth registration, network.
  minvs.clear();
  stock("ot_config.psm_model", MIOT_PRODUCT_MODEL);
  stock("ot_config.psm_token", "ffeeddccbbaa99887766554433221100", 0xFE);
  stock("ot_config.psm_token", Token);
  stock("ble.config", std::string(12, '\x07') + std::string(32, '\x01'));
  stock("ot_config.uid", "1234567890");
  stock("ot_config.gmt_offset", "7200");
  stock("ot_config.country_domain", "us");
  stock("network.ssid", "stock-net");
  stock("network.password", "stock-password");
  stock_boot();
  const auto &s = staged;
  const auto &e = s.enrollment;
  assert(e.lan_token_present && e.lan_token[0] == 0x00 && e.lan_token[1] == 0x11 &&
         e.lan_token[15] == 0xff);
  assert(e.account_uid == 1234567890 && e.cloud_enabled && e.gmt_offset_seconds == 7200);
  assert(e.cloud_region[0] == 'u' && s.radio_country[0] == 'U');
  assert(e.ble_registration_present && e.ble_registration[11] == 7);
  assert(s.wifi.ssid_size == 9 && !memcmp(s.wifi.ssid.data(), "stock-net", 9));
  assert(!strcmp(reinterpret_cast<const char *>(fixture::config.sta.ssid), "stock-net"));
  // The enrollment record, from this chip's identity, for LAN and the Cloud and for a start that
  // finds no journal.
  assert(fixture::factory && fixture::xiaomi["did"].size() == 8 &&
         fixture::xiaomi["mac"].size() == 6);
  assert(fixture::xiaomi["lan_token"] ==
         std::vector<uint8_t>(e.lan_token.begin(), e.lan_token.end()));
  assert(fixture::xiaomi["cloud_enabled"][0] == 1 && fixture::region == ('u' | 's' << 8));
  // Without a valid identity, or when the record cannot be written: the network alone.
  for (int attempt = 0; attempt < 2; ++attempt) {
    identity_valid = attempt != 0;
    record_error = attempt ? 7 : 0;
    stock_boot();
    assert(!staged.enrollment.lan_token_present && !staged.enrollment.account_uid &&
           !staged.enrollment.ble_registration_present && staged.wifi.ssid_size == 9);
  }
  identity_valid = true;
  record_error = 0;
  // Read once: the journal exists from now on, and a second start takes it from there.
  minvs.clear();
  // A region this image does not serve: the account without the Cloud; a network whose password
  // is too short is left out.
  stock("ot_config.psm_model", MIOT_PRODUCT_MODEL);
  stock("ot_config.psm_token", Token);
  stock("ot_config.uid", "99");
  stock("ot_config.country_domain", "zz");
  stock("network.ssid", "stock-net");
  stock("network.password", "short");
  stock_boot();
  const auto &t = staged;
  assert(t.enrollment.account_uid == 99 && !t.enrollment.cloud_enabled);
  assert(t.enrollment.cloud_region == deployment_region::Cloud && !t.wifi.ssid_size);
  // An unbound stock unit: the token alone.
  minvs.clear();
  stock("ot_config.psm_model", MIOT_PRODUCT_MODEL);
  stock("ot_config.psm_token", Token);
  stock("ot_config.uid", "");
  stock_boot();
  assert(staged.enrollment.lan_token_present && !staged.enrollment.account_uid &&
         !staged.enrollment.cloud_enabled);
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
  // An unbound stock token is still an independent way in after the last fabric is removed.
  stock("network.ssid", "stock-net");
  stock("network.password", "stock-password");
  stock_boot();
  FabricBoot(1);
  CheckIndependentLanAccess();
#endif
  // Another model, or no `minvs`: nothing.
  minvs.clear();
  stock("ot_config.psm_model", !strcmp(MIOT_PRODUCT_MODEL, "mijia.vacuum.v2")
                                   ? "zhimi.airpurifier.mb3"
                                   : "mijia.vacuum.v2");
  stock("ot_config.psm_token", Token);
  stock_boot();
  assert(!staged.enrollment.lan_token_present);
  reset("", false);
  assert(threeh_wifi_boot() == 0);
  assert(!staged.enrollment.lan_token_present);
  // A provisioned enrollment record wins over `minvs`.
  minvs.clear();
  stock("ot_config.psm_model", MIOT_PRODUCT_MODEL);
  stock("ot_config.psm_token", Token);
  std::vector<uint8_t> image(minvs);
  image.resize(STOCK_RECORDS_BYTES, 0xFF);
  stub_minvs = image.data();
  reset("", false);
  fixture::factory = true;
  assert(threeh_wifi_boot() == 0);
  stub_minvs = nullptr;
  assert(staged.enrollment.lan_token[0] == 0x42 && staged.enrollment.account_uid == 42);
  // A journal that exists already: `minvs` is not read again.
  stub_minvs = image.data();
  fixture::factory = false;
  broker.~Broker();
  new (&broker) WB::Broker(storage);
  assert(threeh_wifi_boot() == 0);
  stub_minvs = nullptr;
  assert(staged.enrollment.lan_token[0] == 0x42);
  // The stock firmware's soft-AP mode, to which the SDK adds the station: a station only, so the
  // radio starts in an image without a soft-AP.
  reset("", false);
  fixture::mode = WIFI_MODE_APSTA;
  assert(threeh_wifi_boot() == 0 && fixture::mode == WIFI_MODE_STA);
  assert(driver.Init(&status) == 0 && fixture::started);
  puts("Stock migration: token, account, region, offset, registration and network imported once; "
       "another model, no minvs or a provisioned record leave it; the stock soft-AP mode is "
       "left for a station");
}
#if !(defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1)
/* An account missing from the journal while the original settings have one. */
void StockAccount() {
  std::vector<uint8_t> image;
  const auto original = [&](const char *uid, const char *token = Token, const char *region = "de") {
    minvs.clear();
    stock("ot_config.psm_model", MIOT_PRODUCT_MODEL);
    stock("ot_config.uid", "5", 0xFE);
    stock("ot_config.psm_token", token);
    if (uid)
      stock("ot_config.uid", uid);
    stock("ot_config.gmt_offset", "7200");
    stock("ot_config.country_domain", region);
    stock("network.ssid", "stock-net");
    stock("network.password", "stock-password");
    image = minvs;
    image.resize(STOCK_RECORDS_BYTES, 0xFF);
  };
  const auto start = [&](bool installed_by_stock = false) {
    const auto journal = fixture::record;
    const auto record = fixture::xiaomi;
    const auto region = fixture::region;
    reset("", false);
    fixture::record = journal;
    fixture::record_present = true;
    fixture::xiaomi = record;
    fixture::region = region;
    fixture::factory = true;
    stub_minvs = stub_minvs_writable = image.data();
    from_stock = installed_by_stock;
    assert(threeh_wifi_boot() == 0 && driver.Init(&status) == 0);
    emit(WIFI_EVENT_STA_START);
    from_stock = false;
  };
  const auto account = [] { return broker.CommittedState()->enrollment.account_uid; };
  const auto token = [] { return broker.CommittedState()->enrollment.lan_token; };
  const auto original_account = [&] {
    stock_records_t r;
    assert(stock_records_parse(
        [](void *c, uint32_t at, void *out, size_t n) {
          memcpy(out, static_cast<uint8_t *>(c) + at, n);
          return true;
        },
        image.data(), STOCK_RECORDS_BYTES, MIOT_PRODUCT_MODEL, &r));
    assert(r.model && r.token_present && r.ssid_size == 9 && !r.skipped);
    return r.account;
  };
  XiaomiEnrollment::Snapshot snapshot;

  // The unit that lost it: unbound by an older version, which left the original settings alone.
  original("1234567890");
  stock_boot();
  emit(WIFI_EVENT_STA_START);
  assert(account() == 1234567890);
  assert(broker.ForgetAccount() == Result::Ok);
  start();
  assert(account() == 1234567890 && xiaomi_enrollment().Read(snapshot) &&
         snapshot.data.account_uid == 1234567890 && snapshot.data.cloud_enabled &&
         snapshot.data.gmt_offset_seconds == 7200 && snapshot.data.cloud_region[0] == 'd');
  assert(broker.CommittedState()->wifi.ssid_size == 9 && staged.wifi.ssid_size == 9);

  // A LAN token of another origin, such as Matter, is kept, and does not stand in the way.
  original("1234567890", "ffeeddccbbaa99887766554433221100");
  assert(broker.ForgetAccount() == Result::Ok);
  start();
  assert(account() == 1234567890 && token()[0] == 0x00 && token()[1] == 0x11);

  // Unbound now: gone from both, with one bit of the original settings changed.
  const auto before = image;
  stub_minvs = stub_minvs_writable = image.data();
  assert(wifi_broker_forget_account() && !account() && !original_account());
  unsigned changed = 0;
  for (size_t at = 0; at < image.size(); ++at)
    if (image[at] != before[at]) {
      assert(before[at] == 0xFF && image[at] == 0xFE);
      ++changed;
    }
  assert(changed == 1);
  start();
  start(true);
  assert(!account());
  // Its owner binds it again under the original firmware.
  original("42");
  start(true);
  assert(account() == 42);

  // The original settings cannot be written: still bound, and the Cloud hears so.
  stub_minvs_writable = nullptr;
  assert(!wifi_broker_forget_account() && account() == 42);
  // No such partition: nothing there to bind it again.
  stub_minvs = nullptr;
  assert(wifi_broker_forget_account() && !account());

  // A factory reset: the account goes from both, the original token and network stay there.
  original("42");
  start();
  assert(account() == 42);
  threeh_wifi_factory_reset();
  assert(!original_account());
  start(true);
  assert(!account() && token()[1] != 0x11);
  // One by an older version left it there: not taken back, until the original firmware ran.
  original("42");
  start();
  assert(!account());
  start(true);
  assert(account() == 42);

  // An account of this firmware's own is never replaced.
  assert(wifi_broker_set_account(77, "de", 0) == WIFI_BROKER_ACCOUNT_SET);
  start(true);
  assert(account() == 77);
  // None there, none left there, or a region this image does not serve.
  assert(broker.ForgetAccount() == Result::Ok);
  for (const char *uid : {"", static_cast<const char *>(nullptr)}) {
    original(uid);
    start(true);
    assert(!account());
  }
  original("42", Token, "zz");
  start(true);
  assert(!account());

  // A unit without any token, set up with Matter alone and bound later under the original firmware.
  stub_minvs = stub_minvs_writable = nullptr;
  reset("saved", false);
  fixture::factory = false;
  fixture::xiaomi.clear();
  assert(threeh_wifi_boot() == 0 && driver.Init(&status) == 0);
  emit(WIFI_EVENT_STA_START);
  assert(!broker.CommittedState()->enrollment.lan_token_present);
  original("42");
  start(true);
  assert(account() == 42 && token()[1] == 0x11 && fixture::xiaomi["lan_token"][1] == 0x11);
  stub_minvs = stub_minvs_writable = nullptr;
  puts("Stock account: taken when missing, whatever the token; gone from both after an unbind or a "
       "factory reset");
}
#endif
void BenchStationMigration() {
  // Synthetic B6/J1 KVS layout. The board saves two fixed-size byte arrays.
  constexpr auto key = "rvc-sta-v1";
  std::vector<uint8_t> profile(96);
  profile[0] = 'J';
  std::fill_n(profile.begin() + 32, 8, 'a');
  reset("", false);
  fixture::legacy[key] = profile;
  assert(threeh_wifi_boot() == CHIP_NO_ERROR && fixture::legacy.at(key) == profile);
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
  assert(staged.wifi.ssid_size == 1 && staged.wifi.password_size == 8);
  assert(!memcmp(fixture::config.sta.ssid, profile.data(), 32));
  assert(!memcmp(fixture::config.sta.password, profile.data() + 32, 64));
  WB::Record saved;
  assert(WB::Decode(fixture::record, saved) && WB::Equal(saved.candidate, staged));
  assert(!staged.enrollment.lan_token_present && !staged.enrollment.account_uid);

  // A journal wins even if a different bench profile survives. The same holds for
  // the empty reset record. A damaged journal is never a first boot.
  const auto restart = [&]() {
    auto journal = fixture::record;
    reset("", false);
    fixture::record = journal;
    fixture::record_present = true;
    fixture::legacy[key] = profile;
    fixture::legacy[key][0] = 'K';
    return threeh_wifi_boot();
  };
  assert(restart() == CHIP_NO_ERROR && staged.wifi.ssid[0] == 'J');
  threeh_wifi_factory_reset();
  assert(restart() == CHIP_NO_ERROR && !staged.wifi.ssid_size && !staged.wifi.password_size);
  fixture::record[0] ^= 1;
  assert(restart() != CHIP_NO_ERROR);

  // A bad fallback must have no effect when IDF, stock or a legacy SDK backup wins.
  reset("idf", false);
  fixture::legacy[key] = {0};
  assert(threeh_wifi_boot() == CHIP_NO_ERROR && staged.wifi.ssid_size == 3);
  reset("", false);
  minvs.clear();
  stock("ot_config.psm_model", MIOT_PRODUCT_MODEL);
  stock("network.ssid", "stock");
  minvs.resize(STOCK_RECORDS_BYTES, 0xFF);
  stub_minvs = minvs.data();
  fixture::legacy[key] = {0};
  assert(threeh_wifi_boot() == CHIP_NO_ERROR && staged.wifi.ssid_size == 5);
  // The committed Matter fabric was using J1, even if stock left a different
  // station. On an uncommissioned device, retain the stock choice instead.
  for (unsigned fabrics : {0u, 1u}) {
    reset("", false);
    stub_minvs = minvs.data();
    fixture::fabrics = fabrics;
    fixture::legacy[key] = profile;
    assert(threeh_wifi_boot() == CHIP_NO_ERROR);
    assert(staged.wifi.ssid_size == (fabrics ? 1 : 5));
    assert(staged.wifi.ssid[0] == (fabrics ? 'J' : 's'));
  }
  reset("", false);
  stub_minvs = minvs.data();
  fixture::fabrics = 1;
  fixture::legacy[key] = profile;
  fixture::legacy["wifi-ssid"] = {'a', 'b'};
  fixture::legacy["wifi-pass"] = {};
  assert(threeh_wifi_boot() == CHIP_NO_ERROR && staged.wifi.ssid_size == 2);
  stub_minvs = nullptr;
  reset("", false);
  fixture::legacy[key] = {0};
  fixture::legacy["wifi-ssid"] = {'a', 'b'};
  fixture::legacy["wifi-pass"] = {};
  assert(threeh_wifi_boot() == CHIP_NO_ERROR && staged.wifi.ssid_size == 2);

  // The committed profile survives an interrupted journal write. Malformed
  // records must not create an empty journal that would suppress a later retry.
  const auto reject = [&](const std::vector<uint8_t> &bad, bool fail_write = false) {
    reset("", false);
    fixture::fail_write = fail_write;
    fixture::legacy[key] = bad;
    assert(threeh_wifi_boot() != CHIP_NO_ERROR && !fixture::record_present);
    assert(fixture::legacy.at(key) == bad);
  };
  auto bad = profile;
  bad.resize(95);
  reject(bad);
  bad.resize(97);
  reject(bad);
  reject(std::vector<uint8_t>(96)); // Missing SSID.
  bad = profile;
  bad[2] = 'x'; // Nonzero SSID suffix after the first NUL.
  reject(bad);
  bad = profile;
  bad[39] = 0; // Short passphrase.
  reject(bad);
  bad = profile;
  bad[41] = 'x'; // Nonzero passphrase suffix after the first NUL.
  reject(bad);
  reject(profile, true);
  for (size_t length : {0, 64}) {
    reset("", false);
    std::vector<uint8_t> full(96);
    std::fill_n(full.begin(), 32, 's');
    std::fill_n(full.begin() + 32, length, 'f');
    fixture::legacy[key] = full;
    assert(threeh_wifi_boot() == CHIP_NO_ERROR);
    assert(staged.wifi.ssid_size == 32 && staged.wifi.password_size == length);
  }
  puts("MJSTG1 bench station migration passed");
#else
  assert(!staged.wifi.ssid_size && !staged.wifi.password_size);
  puts("3H ignores the MJSTG1 bench station");
#endif
}
} // namespace
int main() {
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
  LastFabric();
  LastFabricEnrollment();
  LastFabricPrivateToken();
  LastFabricLocalToken();
#endif
  StockMigration();
#if !(defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1)
  StockAccount();
#endif
  BenchStationMigration();
  XiaomiSetup();
#ifdef RVC_SOFTAP_OWNER
  OwnerReset();
#endif
#ifdef RVC_SOFTAP
  SoftAPSetup();
#endif
  XiaomiFailures();
  FullStorage();
  ExistingNetwork();
  PasswordAndBusy();
  RollbackAndTimeout();
  RemovalAndRestage();
  ScansAndValidation();
  BootAndMigration();
  ReceiptsAndReset();
  TokenRenewal();
  PrimaryLanProvision();
  IPv6AndStaleIP();
  FailuresAndReceiptWait();
  JointDecisionCuts();
  puts("wifi_broker_platform: 17 groups pass (production driver with fake SDK/radio)");
}
