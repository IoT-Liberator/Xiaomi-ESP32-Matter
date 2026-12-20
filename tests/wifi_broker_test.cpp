#include "support/wifi_broker_fake_storage.h"
#include "wifi_broker.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>

using namespace wifi_broker;

namespace {
State Network(const char *name, const char *password = "synthetic-pass") {
  State s;
  s.wifi.ssid_size = static_cast<uint8_t>(strlen(name));
  memcpy(s.wifi.ssid.data(), name, s.wifi.ssid_size);
  if (s.wifi.ssid_size) {
    s.wifi.password_size = static_cast<uint8_t>(strlen(password));
    memcpy(s.wifi.password.data(), password, s.wifi.password_size);
  }
  // Entirely synthetic, not valid device/account identity.
  s.enrollment.lan_token_present = true;
  s.enrollment.lan_token.fill(0x51);
  s.enrollment.account_uid = 0x0102030405060708ULL;
  return s;
}

void Initialize(Broker &b, const State &old) {
  assert(b.Open(old) == Result::Ok);
  assert(!b.CommittedState());
  assert(Equal(*b.RecoveryTarget(), old));
  assert(b.FinishRecovery(b.Generation(), old) == Result::Ok);
  assert(Equal(*b.CommittedState(), old));
}

void PrimaryLanProvision() {
  FakeStorage storage;
  Broker broker(storage);
  State matter_only = Network("matter-only");
  matter_only.enrollment.account_uid = 0;
  matter_only.enrollment.lan_token_present = false;
  matter_only.enrollment.lan_token.fill(0);
  Initialize(broker, matter_only);
  std::array<uint8_t, 16> token{};
  token.fill(0x71);
  auto writes = storage.writes;
  assert(broker.ProvisionLanToken(token) == Result::Ok && storage.writes == writes + 1);
  assert(broker.CommittedState()->enrollment.lan_token == token &&
         broker.CommittedState()->enrollment.lan_token_present &&
         !broker.CommittedState()->enrollment.cloud_enabled);
  assert(broker.ProvisionLanToken(token) == Result::Ok && storage.writes == writes + 1);
  token.fill(0x72);
  assert(broker.ProvisionLanToken(token) == Result::Invalid && storage.writes == writes + 1);
  Broker reboot(storage);
  assert(reboot.Open(matter_only) == Result::Ok);
  const State recovered = *reboot.RecoveryTarget();
  assert(reboot.FinishRecovery(reboot.Generation(), recovered) == Result::Ok &&
         reboot.CommittedState()->enrollment.lan_token[0] == 0x71);
  FakeStorage broken;
  Broker failed(broken);
  Initialize(failed, matter_only);
  broken.fail_write = true;
  assert(failed.ProvisionLanToken(token) == Result::StorageError && failed.Blocked());
}

uint64_t Ready(Broker &b, Owner owner, const State &next) {
  uint64_t g = 0;
  assert(b.Prepare(owner, next, true, g) == Result::Ok);
  assert(g && !b.CommittedState());
  assert(b.Applied(owner, g, next) == Result::Ok);
  if (next.wifi.ssid_size) {
    assert(b.Associated(owner, g) == Result::Ok);
    assert(b.IpReady(owner, g) == Result::Ok);
  }
  return g;
}

void Rechecksum(Blob &blob) {
  // Independent fixture CRC, including correctly checksummed malformed encodings.
  uint32_t crc = 0xffffffff;
  for (size_t i = 0; i < blob.size() - 4; ++i) {
    uint32_t byte = blob[i];
    for (unsigned bit = 0; bit < 8; ++bit) {
      bool low = ((crc ^ byte) & 1) != 0;
      crc >>= 1;
      if (low)
        crc ^= 0xedb88320;
      byte >>= 1;
    }
  }
  crc = ~crc;
  for (unsigned i = 0; i < 4; ++i)
    blob[blob.size() - 4 + i] = static_cast<uint8_t>(crc >> (8 * i));
}

void CodecChecks() {
  Record r;
  r.generation = 0x0102030405060708ULL;
  r.previous = r.candidate = Network("same");
  r.previous.enrollment.gmt_offset_seconds = r.candidate.enrollment.gmt_offset_seconds = -3600;
  Blob blob;
  assert(Encode(r, blob));
  assert(memcmp(blob.data(), "WBRK\2\0\0\0\10\7\6\5\4\3\2\1", 16) == 0);
  assert(blob[16] == 4 && blob[17] == 14);
  assert(memcmp(blob.data() + 18, "same", 4) == 0);
  Blob crc = blob;
  Rechecksum(crc);
  assert(crc == blob);
  Record decoded;
  assert(Decode(blob, decoded));
  assert(Equal(decoded.previous, r.previous));
  assert(decoded.generation == r.generation);
  // All 4096 single-bit corruptions must fail without modifying output.
  for (size_t byte = 0; byte < blob.size(); ++byte) {
    for (unsigned bit = 0; bit < 8; ++bit) {
      Blob corrupt = blob;
      corrupt[byte] ^= 1 << bit;
      assert(!Decode(corrupt, decoded));
      assert(decoded.generation == r.generation);
    }
  }
  // Header, noncanonical Boolean, reserved bytes, version and lengths, with valid CRC.
  for (size_t offset :
       {size_t(4), size_t(5), size_t(6), size_t(7), size_t(16), size_t(115), size_t(400)}) {
    Blob malformed = blob;
    malformed[offset] = 0xff;
    Rechecksum(malformed);
    assert(!Decode(malformed, decoded));
  }
  Record invalid = r;
  invalid.owner = Owner::Xiaomi;
  assert(!Encode(invalid, crc));
  invalid = r;
  invalid.phase = Phase::Prepared;
  assert(!Encode(invalid, crc));
  invalid.owner = Owner::Matter;
  invalid.generation = 0;
  assert(!Encode(invalid, crc));
  invalid.generation = 1;
  assert(Encode(invalid, crc));
  invalid.phase = Phase::Committed;
  assert(Encode(invalid, crc));
}

void Validation() {
  State good = Network("fixture");
  assert(Valid(good));
  assert(Valid(Network("")));
  assert(Valid(Network("open", "")));
  State max = good;
  max.wifi.ssid_size = 32;
  max.wifi.ssid.fill(0x80); // Opaque SSID bytes, not a C string.
  max.wifi.password_size = 64;
  max.wifi.password.fill('F');
  assert(Valid(max));
  max.wifi.password[63] = 'g';
  assert(!Valid(max));
  max.wifi.password[63] = '\n';
  assert(!Valid(max));
  State bad = good;
  bad.wifi.ssid_size = 33;
  assert(!Valid(bad));
  bad = good;
  bad.wifi.password_size = 65;
  assert(!Valid(bad));
  bad = good;
  bad.wifi.ssid[31] = 1;
  assert(!Valid(bad));
  bad = good;
  bad.wifi.password[63] = 1;
  assert(!Valid(bad));
  assert(!Valid(Network("fixture", "short")));
  bad = good;
  bad.wifi.channel = 14;
  assert(!Valid(bad));
  bad = good;
  bad.wifi.minimum_auth = 8;
  assert(!Valid(bad));
  bad = good;
  bad.wifi.minimum_rssi = 1;
  assert(!Valid(bad));
  bad = good;
  bad.wifi.sae_pwe = 3;
  assert(!Valid(bad));
  bad = good;
  bad.wifi.pmf_capable = false;
  bad.wifi.pmf_required = true;
  assert(!Valid(bad));
  bad = good;
  bad.wifi.bssid[0] = 2;
  assert(!Valid(bad));
  bad.wifi.bssid_set = true;
  assert(Valid(bad));
  bad.wifi.bssid[0] = 1;
  assert(!Valid(bad));
  bad.wifi.bssid[0] = 0;
  assert(!Valid(bad));
  bad = good;
  bad.radio_country[0] = 'U';
  assert(!Valid(bad));
  bad = good;
  bad.enrollment.cloud_region[0] = 'u';
  assert(!Valid(bad));
  bad = good;
  bad.enrollment.cloud_enabled = true;
  bad.enrollment.account_uid = 0;
  assert(!Valid(bad));
  bad = good;
  bad.enrollment.lan_token_present = false;
  assert(!Valid(bad));
  bad.enrollment.lan_token.fill(0);
  assert(Valid(bad));
  bad.enrollment.lan_token_present = true;
  assert(!Valid(bad));
  bad = good;
  bad.enrollment.ble_registration_present = true;
  assert(!Valid(bad));
  bad.enrollment.ble_registration.fill(0x35);
  assert(Valid(bad));
  bad.enrollment.ble_registration_present = false;
  assert(!Valid(bad));
  bad = good;
  bad.enrollment.gmt_offset_seconds = -50401;
  assert(!Valid(bad));
  bad.enrollment.gmt_offset_seconds = 50401;
  assert(!Valid(bad));
}

void OwnershipAndReadiness() {
  for (Owner owner : {Owner::Matter, Owner::Xiaomi}) {
    FakeStorage storage;
    Broker b(storage);
    State old = Network("same", "old-password"), next = Network("same", "new-password");
    Initialize(b, old);
    assert(b.Open(old) == Result::Busy);
    assert(!b.RecoveryTarget());
    assert(b.FinishRecovery(b.Generation(), old) == Result::NotReady);
    Owner other = owner == Owner::Matter ? Owner::Xiaomi : Owner::Matter;
    uint64_t g = 99;
    assert(b.Prepare(Owner::None, next, true, g) == Result::Invalid && g == 0);
    assert(b.Prepare(Owner::Xiaomi, next, false, g) == Result::Busy);
    State invalid = next;
    invalid.wifi.ssid_size = 33;
    assert(b.Prepare(owner, invalid, true, g) == Result::Invalid);
    assert(b.Prepare(owner, next, true, g) == Result::Ok);
    assert(b.CurrentOwner() == owner);
    uint64_t rejected = 99;
    const Blob prepared = storage.bytes;
    assert(b.Prepare(other, old, true, rejected) == Result::Busy && rejected == 0);
    assert(b.Applied(other, g, next) == Result::Stale);
    assert(b.Associated(other, g) == Result::Stale);
    assert(b.IpReady(other, g) == Result::Stale);
    assert(b.LinkLost(other, g) == Result::Stale);
    assert(b.DecideCommit(other, g) == Result::Stale);
    assert(b.FinishCommit(other, g, next) == Result::Stale);
    assert(b.BeginRollback(other, g) == Result::Stale);
    assert(storage.bytes == prepared);
    assert(b.DecideCommit(owner, g) == Result::NotReady);
    assert(b.IpReady(owner, g) == Result::NotReady);
    assert(b.Associated(owner, g) == Result::NotReady);
    assert(b.FinishCommit(owner, g, next) == Result::NotReady);
    assert(b.LinkLost(owner, g) == Result::NotReady);
    assert(b.Applied(owner, g, old) == Result::Invalid); // Same SSID old password is not applied.
    assert(b.Applied(owner, g, next) == Result::Ok);
    assert(b.Applied(owner, g, next) == Result::NotReady);
    assert(b.IpReady(owner, g) == Result::NotReady);
    assert(b.Associated(owner, g) == Result::Ok);
    assert(b.DecideCommit(owner, g) == Result::NotReady);
    assert(b.IpReady(owner, g) == Result::Ok);
    assert(b.LinkLost(owner, g) == Result::Ok);
    assert(b.DecideCommit(owner, g) == Result::NotReady);
    assert(b.Associated(owner, g) == Result::Ok);
    assert(b.IpReady(owner, g) == Result::Ok);
    assert(b.DecideCommit(owner, g) == Result::Ok);
    assert(!b.CommittedState());
    assert(b.BeginRollback(owner, g) == Result::NotReady); // Never undo a durable decision.
    assert(b.FinishCommit(owner, g, old) == Result::Invalid);
    assert(b.FinishCommit(owner, g, next) == Result::Ok);
    assert(Equal(*b.CommittedState(), next));
    assert(b.LinkLost(owner, g) ==
           Result::NotReady); // Cloud/link loss cannot revert committed WLAN.
    assert(b.BeginRollback(owner, g) == Result::NotReady);
  }
}

void EnrollmentAndRemoval() {
  FakeStorage storage;
  Broker b(storage);
  State old = Network("old");
  Initialize(b, old);
  State next = Network("new");
  next.enrollment.account_uid++;
  next.enrollment.cloud_enabled = true;
  next.enrollment.ble_registration_present = true;
  next.enrollment.ble_registration.fill(0x35);
  uint64_t g;
  assert(b.Prepare(Owner::Matter, next, true, g) == Result::Invalid);
  State rotated = next;
  rotated.enrollment.lan_token[0]++;
  assert(b.Prepare(Owner::Xiaomi, rotated, true, g) == Result::Invalid);
  rotated.enrollment.lan_token.fill(0);
  rotated.enrollment.lan_token_present = false;
  assert(b.Prepare(Owner::Xiaomi, rotated, true, g) == Result::Invalid);
  g = Ready(b, Owner::Xiaomi, next);
  assert(b.BeginRollback(Owner::Xiaomi, g) == Result::Ok);
  assert(Equal(*b.RecoveryTarget(), old));
  assert(b.FinishRecovery(g - 1, old) == Result::Stale);
  assert(b.FinishRecovery(b.Generation(), next) == Result::Invalid);
  assert(b.FinishRecovery(b.Generation(), old) == Result::Ok);
  uint64_t new_g = Ready(b, Owner::Xiaomi, next);
  assert(new_g > g);
  assert(b.IpReady(Owner::Xiaomi, g) == Result::Stale);
  assert(b.DecideCommit(Owner::Xiaomi, g) == Result::Stale);
  assert(b.DecideCommit(Owner::Xiaomi, new_g) == Result::Ok);
  assert(b.FinishCommit(Owner::Xiaomi, new_g, next) == Result::Ok);
  State removed = next;
  removed.wifi = Wifi{};
  g = Ready(b, Owner::Matter, removed);
  assert(b.Associated(Owner::Matter, g) == Result::NotReady);
  assert(b.DecideCommit(Owner::Matter, g) == Result::Ok);
  assert(b.FinishCommit(Owner::Matter, g, removed) == Result::Ok);
  assert(Equal(*b.CommittedState(), removed));
}

// What a factory reset takes from an enrollment (docs/STORAGE_MAP.md): the owner's binding.
void ForgetOwnerKeepsTheUnit() {
  State s = Network("net");
  s.enrollment.account_uid = 77;
  s.enrollment.cloud_enabled = true;
  s.enrollment.ble_registration_present = true;
  s.enrollment.ble_registration.fill(0x35);
  s.enrollment.gmt_offset_seconds = 7200;
  s.enrollment.cloud_region = {'u', 's'};
  s.radio_country = {'U', 'S'};
  assert(Valid(s));
  State before = s;
  ForgetOwner(s.enrollment);
  assert(Valid(s));
  assert(s.enrollment.account_uid == 0 && !s.enrollment.cloud_enabled &&
         !s.enrollment.ble_registration_present && !s.enrollment.gmt_offset_seconds);
  assert((s.enrollment.ble_registration == std::array<uint8_t, 12>{}));
  assert(s.enrollment.lan_token_present == before.enrollment.lan_token_present &&
         s.enrollment.lan_token == before.enrollment.lan_token);
  assert(s.enrollment.cloud_region == before.enrollment.cloud_region &&
         s.radio_country == before.radio_country);
}

// The Cloud's unbind: the account goes, the network, token and region stay; refused while a
// transaction is open, and a failed write blocks the broker.
void CloudUnbind() {
  FakeStorage storage;
  Broker b(storage);
  State s = Network("net");
  s.enrollment.cloud_enabled = true;
  s.enrollment.gmt_offset_seconds = 3600;
  Initialize(b, s);
  uint64_t generation = b.Generation();
  uint64_t g = 0;
  State other = s;
  other.wifi = Network("other").wifi;
  assert(b.Prepare(Owner::Matter, other, true, g) == Result::Ok);
  assert(b.ForgetAccount() == Result::Busy);
  assert(b.BeginRollback(Owner::Matter, g) == Result::Ok);
  assert(b.FinishRecovery(g, s) == Result::Ok);
  generation = b.Generation();
  size_t writes = storage.writes;
  assert(b.ForgetAccount() == Result::Ok && storage.writes == writes + 1);
  assert(b.Generation() == generation && b.DurablePhase() == Phase::Steady);
  const State *now = b.CommittedState();
  assert(now && !now->enrollment.account_uid && !now->enrollment.cloud_enabled &&
         !now->enrollment.gmt_offset_seconds);
  assert(now->wifi.ssid_size == s.wifi.ssid_size &&
         now->enrollment.lan_token == s.enrollment.lan_token);
  Broker reopened(storage);
  assert(reopened.Open(State{}) == Result::Ok);
  assert(reopened.RecoveryTarget() && !reopened.RecoveryTarget()->enrollment.account_uid);
  storage.fail_write = true;
  assert(b.ForgetAccount() == Result::StorageError && b.Blocked());
}

// Clearing the network cannot discard enrollment or resurrect the bootstrap station.
void ForgetNetwork() {
  FakeStorage storage;
  Broker b(storage);
  State s = Network("owner");
  s.enrollment.gmt_offset_seconds = 3600;
  s.enrollment.cloud_enabled = true;
  Initialize(b, s);
  State candidate = s;
  candidate.wifi = Network("pending").wifi;
  uint64_t g;
  assert(b.Prepare(Owner::Matter, candidate, true, g) == Result::Ok);
  assert(b.ForgetNetwork() == Result::Busy);
  assert(b.BeginRollback(Owner::Matter, g) == Result::Ok);
  assert(b.ForgetNetwork() == Result::Busy);
  assert(b.FinishRecovery(g, s) == Result::Ok);
  const size_t writes = storage.writes;
  assert(b.ForgetNetwork() == Result::Ok && storage.writes == writes + 1);
  State expected = s;
  expected.wifi = Wifi{};
  assert(b.Generation() == g && Equal(*b.CommittedState(), expected));
  Broker reboot(storage);
  assert(reboot.Open(s) == Result::Ok && Equal(*reboot.RecoveryTarget(), expected));

  FakeStorage broken;
  Broker failed(broken);
  Initialize(failed, s);
  broken.fail_write = true;
  assert(failed.ForgetNetwork() == Result::StorageError && failed.Blocked());
}

void StaleRestore() {
  FakeStorage storage;
  Broker b(storage);
  State old = Network("same"), next = Network("new");
  Initialize(b, old);
  uint64_t g1 = Ready(b, Owner::Matter, next);
  assert(b.BeginRollback(Owner::Matter, g1) == Result::Ok);
  assert(b.FinishRecovery(g1, old) == Result::Ok);
  uint64_t g2 = Ready(b, Owner::Xiaomi, next);
  assert(b.BeginRollback(Owner::Xiaomi, g2) == Result::Ok);
  Blob evidence = storage.bytes;
  assert(b.FinishRecovery(g1, old) == Result::Stale);
  assert(storage.bytes == evidence && !b.CommittedState());
  assert(b.FinishRecovery(g2, old) == Result::Ok);
}

void PowerCuts() {
  unsigned cases = 0;
  for (Owner owner : {Owner::Matter, Owner::Xiaomi}) {
    for (State old : {Network(""), Network("other"), Network("same", "old-password")}) {
      State next = Network("same", "new-password");
      if (owner == Owner::Xiaomi) {
        next.enrollment.account_uid++;
        next.enrollment.cloud_enabled = true;
      }
      for (unsigned cut = 0; cut <= 6; ++cut) {
        FakeStorage storage;
        {
          Broker b(storage);
          Initialize(b, old);
          uint64_t g = 0;
          if (cut >= 1)
            assert(b.Prepare(owner, next, true, g) == Result::Ok);
          if (cut >= 2)
            assert(b.Applied(owner, g, next) == Result::Ok);
          if (cut >= 3)
            assert(b.Associated(owner, g) == Result::Ok);
          if (cut >= 4)
            assert(b.IpReady(owner, g) == Result::Ok);
          if (cut >= 5)
            assert(b.DecideCommit(owner, g) == Result::Ok);
          if (cut >= 6)
            assert(b.FinishCommit(owner, g, next) == Result::Ok);
        }
        Broker reboot(storage);
        assert(reboot.Open(Network("ignored-factory")) == Result::Ok);
        State expected = cut >= 5 ? next : old;
        assert(Equal(*reboot.RecoveryTarget(), expected));
        assert(reboot.FinishRecovery(reboot.Generation(), expected) == Result::Ok);
        assert(Equal(*reboot.CommittedState(), expected));
        uint64_t g;
        assert(reboot.Prepare(owner, next, true, g) == Result::Ok);
        assert(g == (cut == 0 ? 1 : 2));
        ++cases;
      }
    }
  }
  assert(cases == 42);
  printf("Power-cut prefixes: %u\n", cases);
}

void UncertainWrites() {
  unsigned cases = 0;
  for (Owner owner : {Owner::Matter, Owner::Xiaomi}) {
    // Every durable write: bootstrap, prepare, commit decision, commit compaction,
    // rollback compaction, and boot-recovery compaction.
    for (unsigned point = 0; point < 6; ++point) {
      for (bool persisted : {false, true}) {
        FakeStorage storage;
        State old = Network("same", "old-password"), next = Network("same", "new-password");
        Broker b(storage);
        if (point) {
          Initialize(b, old);
          if (point >= 2) {
            uint64_t g = Ready(b, owner, next);
            if (point == 3)
              assert(b.DecideCommit(owner, g) == Result::Ok);
            if (point == 4)
              assert(b.BeginRollback(owner, g) == Result::Ok);
          }
        }
        storage.fail_write = true;
        storage.write_on_error = persisted;
        uint64_t g = 0;
        if (point == 0)
          assert(b.Open(old) == Result::StorageError);
        if (point == 1)
          assert(b.Prepare(owner, next, true, g) == Result::StorageError && g == 0);
        if (point == 2)
          assert(b.DecideCommit(owner, b.Generation()) == Result::StorageError);
        if (point == 3)
          assert(b.FinishCommit(owner, b.Generation(), next) == Result::StorageError);
        if (point == 4)
          assert(b.FinishRecovery(b.Generation(), old) == Result::StorageError);
        if (point == 5) {
          Broker recovery(storage);
          assert(recovery.Open(old) == Result::Ok);
          assert(recovery.FinishRecovery(recovery.Generation(), old) == Result::StorageError);
          assert(recovery.Blocked());
        } else {
          assert(b.Blocked() && !b.CommittedState() && !b.RecoveryTarget());
          const Blob evidence = storage.bytes;
          assert(b.Prepare(owner, next, true, g) == Result::Busy);
          assert(b.BeginRollback(owner, b.Generation()) == Result::NotReady);
          assert(storage.bytes == evidence);
        }
        storage.fail_write = false;
        Broker reboot(storage);
        assert(reboot.Open(old) == Result::Ok);
        State expected = (point == 3 || (point == 2 && persisted)) ? next : old;
        assert(Equal(*reboot.RecoveryTarget(), expected));
        assert(reboot.FinishRecovery(reboot.Generation(), expected) == Result::Ok);
        assert(Equal(*reboot.CommittedState(), expected));
        ++cases;
      }
    }
  }
  assert(cases == 24);
  printf("Uncertain-write outcomes: %u\n", cases);
}

void CorruptionAndExhaustion() {
  FakeStorage storage;
  State old = Network("fixture");
  Broker b(storage);
  storage.fail_read = true;
  assert(b.Open(old) == Result::StorageError && b.Blocked());
  assert(storage.writes == 0);
  storage.fail_read = false;
  assert(b.Open(old) == Result::Corrupt); // No fallback after an uncertain first read.
  assert(storage.writes == 0);
  Broker initial(storage);
  Initialize(initial, old);
  storage.bytes[40] ^= 0x80;
  Broker corrupt(storage);
  size_t writes = storage.writes;
  assert(corrupt.Open(old) == Result::Corrupt);
  assert(corrupt.Blocked() && !corrupt.RecoveryTarget());
  assert(storage.writes == writes);
  storage.present = false;
  assert(corrupt.Open(old) == Result::Corrupt);
  assert(storage.writes == writes);
  Record exhausted;
  exhausted.generation = std::numeric_limits<uint64_t>::max();
  exhausted.previous = exhausted.candidate = old;
  assert(Encode(exhausted, storage.bytes));
  storage.present = true;
  Broker last(storage);
  Initialize(last, old);
  uint64_t g;
  assert(last.Prepare(Owner::Matter, old, true, g) == Result::Exhausted);
  assert(Equal(*last.CommittedState(), old));
  State invalid = old;
  invalid.wifi.ssid_size = 40;
  FakeStorage empty;
  Broker invalid_boot(empty);
  assert(invalid_boot.Open(invalid) == Result::Invalid && invalid_boot.Blocked());
  assert(empty.writes == 0);
}
// One image, several regions: the table of main/deployment_region.h and what follows from it.
void Regions() {
  namespace region = deployment_region;
  using region::Code;
  // The default state is the default region with its radio country, as before the table.
  wifi_broker::State state;
  assert((state.enrollment.cloud_region == Code{{'d', 'e'}}) &&
         (state.radio_country == Code{{'R', 'O'}}));
  assert(!wifi_broker::RegionMismatch(state) && wifi_broker::Valid(state));
  // The regions served, each with the host derived from it and a radio country the Wi-Fi
  // driver of the pinned SDK documents (esp_wifi_set_country_code).
  const struct {
    const char *cloud, *radio, *host;
  } served[] = {{"de", "RO", "de.ots.io.mi.com"},
                {"i2", "IN", "i2.ots.io.mi.com"},
                {"ru", "01", "ru.ots.io.mi.com"},
                {"sg", "01", "sg.ots.io.mi.com"},
                {"us", "US", "us.ots.io.mi.com"}};
  const std::string driver = " 01 AT AU BE BG BR CA CH CN CY CZ DE DK EE ES FI FR GB GR HK HR HU "
                             "IE IN IS IT JP KR LI LT LU LV MT MX NL NO NZ PL PT RO SE SI SK TW US ";
  assert(sizeof(served) / sizeof(*served) == sizeof(region::Table) / sizeof(*region::Table));
  for (const auto &entry : served) {
    Code cloud{{uint8_t(entry.cloud[0]), uint8_t(entry.cloud[1])}};
    Code radio{{uint8_t(entry.radio[0]), uint8_t(entry.radio[1])}};
    const auto *found = region::Find(cloud);
    assert(found && found->cloud == cloud && found->radio == radio);
    assert(driver.find(std::string(" ") + entry.radio + " ") != std::string::npos);
    char host[region::HostSize];
    memset(host, 0x55, sizeof(host));
    assert(region::Host(cloud, host) && !strcmp(host, entry.host));
    assert(strlen(host) + 1 == sizeof(host)); // Every host fills the buffer exactly.
    state.enrollment.cloud_region = cloud;
    state.radio_country = radio;
    assert(!wifi_broker::RegionMismatch(state) && wifi_broker::Valid(state));
    // The journal carries both fields; a region survives the codec.
    wifi_broker::Record record, decoded;
    record.previous = record.candidate = state;
    wifi_broker::Blob blob;
    assert(wifi_broker::Encode(record, blob) && wifi_broker::Decode(blob, decoded));
    assert(decoded.candidate.enrollment.cloud_region == cloud &&
           decoded.candidate.radio_country == radio);
    // The radio country of another region is refused, with the diagnostic that says so.
    for (const auto &other : served) {
      state.radio_country = {{uint8_t(other.radio[0]), uint8_t(other.radio[1])}};
      bool same = !strcmp(other.radio, entry.radio);
      assert(wifi_broker::Valid(state) == same);
      assert(same || wifi_broker::RegionMismatch(state) == region::Mismatch);
    }
    state.radio_country = radio;
  }
  // No host for any other pair of bytes: the mainland region (its host is not the prefixed
  // form), capitals, a reversed code, erased flash, a prefix of a served code.
  unsigned known = 0;
  for (unsigned value = 0; value < 0x10000; ++value) {
    Code cloud{{uint8_t(value), uint8_t(value >> 8)}};
    char host[region::HostSize];
    memset(host, 0x55, sizeof(host));
    bool routed = region::Host(cloud, host);
    assert(routed == (region::Find(cloud) != nullptr));
    known += routed;
    if (!routed) {
      assert(!host[0]);
      state.enrollment.cloud_region = cloud;
      for (const auto &entry : served) {
        state.radio_country = {{uint8_t(entry.radio[0]), uint8_t(entry.radio[1])}};
        assert(wifi_broker::RegionMismatch(state) == region::Unknown && !wifi_broker::Valid(state));
      }
    }
  }
  assert(known == sizeof(served) / sizeof(*served));
  for (const char *unknown : {"cn", "DE", "ed", "tw", "d\0"}) {
    char host[region::HostSize];
    assert(!region::Host({{uint8_t(unknown[0]), uint8_t(unknown[1])}}, host));
  }
  // A record with an unknown region is not written and not read.
  wifi_broker::Record record;
  wifi_broker::Blob blob;
  record.previous.enrollment.cloud_region = record.candidate.enrollment.cloud_region = {{'c', 'n'}};
  assert(!wifi_broker::Encode(record, blob));
}
} // namespace

int main() {
  Regions();

  CodecChecks();
  PrimaryLanProvision();
  Validation();
  OwnershipAndReadiness();
  EnrollmentAndRemoval();
  ForgetOwnerKeepsTheUnit();
  CloudUnbind();
  ForgetNetwork();
  StaleRestore();
  PowerCuts();
  UncertainWrites();
  CorruptionAndExhaustion();
  puts("wifi_broker: 12 groups passed (synthetic storage; no radio/fabric claims)");
}
