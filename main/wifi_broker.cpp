#include "wifi_broker.h"
#include <algorithm>
#include <cstring>
#include <limits>

namespace wifi_broker {
void Wipe(void *memory, size_t size) {
  volatile uint8_t *p = static_cast<volatile uint8_t *>(memory);
  while (size--)
    *p++ = 0;
}

void ForgetOwner(Enrollment &e) {
  e.account_uid = 0;
  e.cloud_enabled = false;
  e.ble_registration_present = false;
  Wipe(e.ble_registration.data(), e.ble_registration.size());
  e.gmt_offset_seconds = 0;
}

bool UsableToken(const std::array<uint8_t, 16> &token) {
  uint8_t any = 0, all = 0xff;
  for (uint8_t byte : token) {
    any |= byte;
    all &= byte;
  }
  return any != 0 && all != 0xff;
}

bool RenewToken(Enrollment &e, void (*draw)(void *, size_t)) {
  std::array<uint8_t, 16> token{};
  for (int attempt = 0; attempt < 4; ++attempt) {
    draw(token.data(), token.size());
    if (UsableToken(token) && token != e.lan_token) {
      e.lan_token = token;
      e.lan_token_present = true;
      Wipe(token.data(), token.size());
      return true;
    }
  }
  Wipe(token.data(), token.size());
  return false;
}

namespace {
template <size_t N> bool Zero(const std::array<uint8_t, N> &value, size_t start = 0) {
  return std::all_of(value.begin() + start, value.end(), [](uint8_t byte) { return byte == 0; });
}

// Canonical little-endian encoding, including booleans, independent of ABI/padding.
struct Codec {
  Blob &blob;
  bool reading;
  size_t offset;
  bool valid = true;
  void Byte(uint8_t &v) {
    if (reading)
      v = blob[offset++];
    else
      blob[offset++] = v;
  }
  void Bool(bool &v) {
    uint8_t b = v ? 1 : 0;
    Byte(b);
    valid = valid && b <= 1;
    v = b != 0;
  }
  template <size_t N> void Bytes(std::array<uint8_t, N> &v) {
    for (auto &byte : v)
      Byte(byte);
  }
  template <typename T> void Integer(T &v) {
    uint64_t n = reading ? 0 : static_cast<uint64_t>(v);
    for (size_t i = 0; i < sizeof(T); ++i) {
      uint8_t byte = static_cast<uint8_t>(n >> (8 * i));
      Byte(byte);
      if (reading)
        n |= uint64_t(byte) << (8 * i);
    }
    v = static_cast<T>(n);
  }
  void Snapshot(State &state) {
    auto &w = state.wifi;
    Byte(w.ssid_size);
    Byte(w.password_size);
    Bytes(w.ssid);
    Bytes(w.password);
    Byte(w.channel);
    Bool(w.bssid_set);
    Bytes(w.bssid);
    Bool(w.all_channel_scan);
    Bool(w.sort_by_signal);
    Integer(w.minimum_rssi);
    Byte(w.minimum_auth);
    Bool(w.pmf_capable);
    Bool(w.pmf_required);
    Byte(w.sae_pwe);
    Byte(w.failure_retries);
    Integer(w.listen_interval);
    auto &e = state.enrollment;
    Integer(e.account_uid);
    Bool(e.cloud_enabled);
    Bool(e.lan_token_present);
    Bytes(e.lan_token);
    Bool(e.ble_registration_present);
    Bytes(e.ble_registration);
    Bytes(e.cloud_region);
    Integer(e.gmt_offset_seconds);
    Bytes(state.radio_country);
  }
};

uint32_t Crc(const Blob &blob) {
  uint32_t crc = 0xffffffff;
  for (size_t i = 0; i < kBlobSize - 4; ++i) {
    crc ^= blob[i];
    for (unsigned bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320 : 0);
  }
  return ~crc;
}

bool ValidRecord(const Record &r) {
  if (!Valid(r.previous) || !Valid(r.candidate))
    return false;
  if (r.fabric_operation == FabricOperation::None) {
    if (r.fabric_index)
      return false;
  } else if (r.fabric_operation > FabricOperation::NetworkOnly || r.owner != Owner::Matter ||
             r.fabric_index == 0 || r.fabric_index == 255 || r.phase == Phase::Steady) {
    return false;
  }
  if (r.phase == Phase::Steady)
    return r.owner == Owner::None && Equal(r.previous, r.candidate);
  return (r.phase == Phase::Prepared || r.phase == Phase::Committed) && r.generation != 0 &&
         (r.owner == Owner::Matter || r.owner == Owner::Xiaomi);
}
} // namespace

const char *RegionMismatch(const State &s) {
  const auto *region = deployment_region::Find(s.enrollment.cloud_region);
  if (!region)
    return deployment_region::Unknown;
  return s.radio_country == region->radio ? nullptr : deployment_region::Mismatch;
}
bool Valid(const State &s) {
  const auto &w = s.wifi;
  const auto &e = s.enrollment;
  if (w.ssid_size > w.ssid.size() || w.password_size > w.password.size() ||
      !Zero(w.ssid, w.ssid_size) || !Zero(w.password, w.password_size) ||
      (!w.ssid_size && w.password_size) || w.channel > 13 || w.minimum_auth > 7 ||
      w.minimum_rssi > 0 || w.sae_pwe > 2 || (w.pmf_required && !w.pmf_capable) ||
      (!w.bssid_set && !Zero(w.bssid)) || (w.bssid_set && (Zero(w.bssid) || (w.bssid[0] & 1))))
    return false;
  if (w.password_size) {
    if (w.password_size < 8)
      return false;
    for (size_t i = 0; i < w.password_size; ++i) {
      uint8_t c = w.password[i];
      if (c < 32 || c > 126)
        return false;
      if (w.password_size == 64 &&
          !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
        return false;
    }
  }
  return !RegionMismatch(s) && (!e.cloud_enabled || e.account_uid != 0) &&
         (e.lan_token_present != Zero(e.lan_token)) &&
         (e.ble_registration_present != Zero(e.ble_registration)) &&
         e.gmt_offset_seconds >= -14 * 3600 && e.gmt_offset_seconds <= 14 * 3600;
}

bool Equal(const State &a, const State &b) {
  const auto &x = a.wifi;
  const auto &y = b.wifi;
  const auto &e = a.enrollment;
  const auto &f = b.enrollment;
  return x.ssid_size == y.ssid_size && x.password_size == y.password_size && x.ssid == y.ssid &&
         x.password == y.password && x.channel == y.channel && x.bssid_set == y.bssid_set &&
         x.bssid == y.bssid && x.all_channel_scan == y.all_channel_scan &&
         x.sort_by_signal == y.sort_by_signal && x.minimum_rssi == y.minimum_rssi &&
         x.minimum_auth == y.minimum_auth && x.pmf_capable == y.pmf_capable &&
         x.pmf_required == y.pmf_required && x.sae_pwe == y.sae_pwe &&
         x.failure_retries == y.failure_retries && x.listen_interval == y.listen_interval &&
         e.account_uid == f.account_uid && e.cloud_enabled == f.cloud_enabled &&
         e.lan_token_present == f.lan_token_present && e.lan_token == f.lan_token &&
         e.ble_registration_present == f.ble_registration_present &&
         e.ble_registration == f.ble_registration && e.cloud_region == f.cloud_region &&
         e.gmt_offset_seconds == f.gmt_offset_seconds && a.radio_country == b.radio_country;
}

bool Encode(const Record &record, Blob &blob) {
  blob.fill(0);
  if (!ValidRecord(record))
    return false;
  Record r = record;
  blob[0] = 'W';
  blob[1] = 'B';
  blob[2] = 'R';
  blob[3] = 'K';
  blob[4] = 2; // schema version: exact fabric transaction receipt
  blob[5] = static_cast<uint8_t>(r.phase);
  blob[6] = static_cast<uint8_t>(r.owner);
  Codec codec{blob, false, 8};
  codec.Integer(r.generation);
  codec.Snapshot(r.previous);
  codec.Snapshot(r.candidate);
  uint8_t operation = static_cast<uint8_t>(r.fabric_operation);
  codec.Byte(operation);
  codec.Byte(r.fabric_index);
  const uint32_t crc = Crc(blob);
  for (unsigned i = 0; i < 4; ++i)
    blob[kBlobSize - 4 + i] = static_cast<uint8_t>(crc >> (8 * i));
  Wipe(&r, sizeof(r));
  return codec.valid;
}

bool Decode(const Blob &blob, Record &record) {
  uint32_t expected = 0;
  for (unsigned i = 0; i < 4; ++i)
    expected |= uint32_t(blob[kBlobSize - 4 + i]) << (8 * i);
  if (blob[0] != 'W' || blob[1] != 'B' || blob[2] != 'R' || blob[3] != 'K' || blob[4] != 2 ||
      expected != Crc(blob))
    return false;
  Blob copy = blob;
  Record r;
  r.phase = static_cast<Phase>(blob[5]);
  r.owner = static_cast<Owner>(blob[6]);
  Codec codec{copy, true, 8};
  codec.Integer(r.generation);
  codec.Snapshot(r.previous);
  codec.Snapshot(r.candidate);
  uint8_t operation = 0;
  codec.Byte(operation);
  r.fabric_operation = static_cast<FabricOperation>(operation);
  codec.Byte(r.fabric_index);
  bool valid = codec.valid && Encode(r, copy) && copy == blob;
  if (valid)
    record = r;
  Wipe(&r, sizeof(r));
  Wipe(copy.data(), copy.size());
  return valid;
}

Broker::~Broker() { Wipe(&record_, sizeof(record_)); }

Result Broker::Save(const Record &r) {
  Blob blob{};
  if (!Encode(r, blob))
    return Result::Invalid;
  Result result = storage_.Write(blob);
  Wipe(blob.data(), blob.size());
  if (result != Result::Ok) {
    mode_ = Mode::Blocked;
    return Result::StorageError;
  }
  record_ = r;
  return Result::Ok;
}

Result Broker::Open(const State &bootstrap) {
  if (mode_ != Mode::Closed && mode_ != Mode::Blocked)
    return Result::Busy;
  bool may_bootstrap = !open_attempted_;
  open_attempted_ = true;
  mode_ = Mode::Blocked;
  Blob blob{};
  Result result = storage_.Read(blob);
  if (result == Result::Ok) {
    if (!Decode(blob, record_))
      result = Result::Corrupt;
  } else if (result == Result::Missing && may_bootstrap) {
    // A previously opened object may not bootstrap after storage disappears.
    // Missing on first boot is delegated to a migration-aware caller only.
    Record initial;
    initial.previous = initial.candidate = bootstrap;
    result = Save(initial);
    Wipe(&initial, sizeof(initial));
  } else if (result == Result::Missing) {
    result = Result::Corrupt;
  }
  Wipe(blob.data(), blob.size());
  if (result == Result::Ok)
    mode_ = Mode::Recovering;
  return result;
}

const State *Broker::RecoveryTarget() const {
  if (mode_ != Mode::Recovering)
    return nullptr;
  return record_.phase == Phase::Prepared ? &record_.previous : &record_.candidate;
}

Result Broker::FinishRecovery(uint64_t generation, const State &verified) {
  const State *target = RecoveryTarget();
  if (!target)
    return Result::NotReady;
  if (generation != record_.generation)
    return Result::Stale;
  if (!Valid(verified) || !Equal(*target, verified))
    return Result::Invalid;
  Record steady;
  steady.generation = record_.generation;
  steady.previous = steady.candidate = *target;
  Result result = record_.phase == Phase::Steady ? Result::Ok : Save(steady);
  Wipe(&steady, sizeof(steady));
  if (result == Result::Ok)
    mode_ = Mode::Idle;
  return result;
}

const State *Broker::CommittedState() const {
  // Consumers must quiesce for any transaction, including before commit decision.
  return mode_ == Mode::Idle ? &record_.candidate : nullptr;
}

Result Broker::Prepare(Owner owner, const State &candidate, bool fully_disarmed,
                       uint64_t &generation) {
  generation = 0;
  if (mode_ != Mode::Idle)
    return Result::Busy;
  if (owner != Owner::Matter && owner != Owner::Xiaomi)
    return Result::Invalid;
  if (owner == Owner::Xiaomi && !fully_disarmed)
    return Result::Busy;
  if (!Valid(candidate))
    return Result::Invalid;
  State comparable = candidate;
  comparable.wifi = record_.candidate.wifi;
  bool enrollment_changed = !Equal(comparable, record_.candidate);
  Wipe(&comparable, sizeof(comparable));
  if ((owner == Owner::Matter && enrollment_changed) ||
      candidate.enrollment.lan_token_present != record_.candidate.enrollment.lan_token_present ||
      candidate.enrollment.lan_token != record_.candidate.enrollment.lan_token)
    return Result::Invalid;
  if (record_.generation == std::numeric_limits<uint64_t>::max())
    return Result::Exhausted;
  Record next = record_;
  next.phase = Phase::Prepared;
  next.owner = owner;
  ++next.generation;
  next.candidate = candidate;
  Result result = Save(next);
  Wipe(&next, sizeof(next));
  if (result == Result::Ok) {
    mode_ = Mode::Applying;
    generation = record_.generation;
  }
  return result;
}

Result Broker::Check(Owner owner, uint64_t generation) const {
  if (mode_ == Mode::Closed || mode_ == Mode::Blocked || mode_ == Mode::Idle ||
      mode_ == Mode::Recovering)
    return Result::NotReady;
  return owner != Owner::None && owner == record_.owner && generation == record_.generation
             ? Result::Ok
             : Result::Stale;
}

bool Broker::ReadyToCommit() const {
  // Matter may remove the current network over CASE. The empty configuration is
  // materialized after the response, retaining Committed until verified.
  return mode_ == Mode::Ready ||
         ((mode_ == Mode::Applied || mode_ == Mode::Applying) && !record_.candidate.wifi.ssid_size);
}

Result Broker::BindFabric(uint8_t index, FabricOperation operation) {
  if (record_.owner != Owner::Matter || !ReadyToCommit())
    return Result::NotReady;
  if (index == 0 || index == 255 || operation == FabricOperation::None ||
      operation > FabricOperation::NetworkOnly)
    return Result::Invalid;
  if (record_.fabric_operation != FabricOperation::None)
    return record_.fabric_operation == operation && record_.fabric_index == index ? Result::Ok
                                                                                  : Result::Stale;
  Record next = record_;
  next.fabric_index = index;
  next.fabric_operation = operation;
  Result result = Save(next);
  Wipe(&next, sizeof(next));
  return result;
}

Result Broker::ForgetNetwork() {
  if (mode_ != Mode::Idle || record_.phase != Phase::Steady || record_.owner != Owner::None)
    return Result::Busy;
  Record next = record_;
  next.previous.wifi = next.candidate.wifi = Wifi{};
  Result result = Save(next);
  Wipe(&next, sizeof(next));
  return result;
}

Result Broker::ForgetAccount() {
  if (mode_ != Mode::Idle || record_.phase != Phase::Steady || record_.owner != Owner::None)
    return Result::Busy;
  Record next = record_;
  ForgetOwner(next.previous.enrollment);
  ForgetOwner(next.candidate.enrollment);
  Result result = Save(next);
  Wipe(&next, sizeof(next));
  return result;
}

Result Broker::SetAccount(uint64_t account, const deployment_region::Entry &region,
                          int32_t gmt_offset) {
  if (mode_ != Mode::Idle || record_.phase != Phase::Steady || record_.owner != Owner::None)
    return Result::Busy;
  if (!account || !record_.candidate.enrollment.lan_token_present)
    return Result::Invalid;
  Record next = record_;
  for (State *state : {&next.previous, &next.candidate}) {
    auto &e = state->enrollment;
    e.account_uid = account;
    e.cloud_enabled = true;
    e.cloud_region = region.cloud;
    e.gmt_offset_seconds = gmt_offset;
    state->radio_country = region.radio;
  }
  Result result = Valid(next.candidate) ? Save(next) : Result::Invalid;
  Wipe(&next, sizeof(next));
  return result;
}

Result Broker::ProvisionLanToken(const std::array<uint8_t, 16> &token) {
  if (mode_ != Mode::Idle || record_.phase != Phase::Steady || record_.owner != Owner::None)
    return Result::Busy;
  if (!UsableToken(token))
    return Result::Invalid;
  if (record_.candidate.enrollment.lan_token_present)
    return record_.candidate.enrollment.lan_token == token ? Result::Ok : Result::Invalid;
  if (record_.generation == std::numeric_limits<uint64_t>::max())
    return Result::Exhausted;
  Record next = record_;
  next.previous.enrollment.lan_token_present = true;
  next.candidate.enrollment.lan_token_present = true;
  next.previous.enrollment.lan_token = token;
  next.candidate.enrollment.lan_token = token;
  ++next.generation;
  Result result = Save(next);
  Wipe(&next, sizeof(next));
  return result;
}

Result Broker::ReplaceCandidate(const State &candidate, uint64_t &generation) {
  generation = 0;
  if (Check(Owner::Matter, record_.generation) != Result::Ok || record_.phase != Phase::Prepared ||
      record_.fabric_operation != FabricOperation::None)
    return Result::NotReady;
  State same = candidate;
  same.wifi = record_.previous.wifi;
  bool allowed = Valid(candidate) && Equal(same, record_.previous);
  Wipe(&same, sizeof(same));
  if (!allowed)
    return Result::Invalid;
  if (record_.generation == std::numeric_limits<uint64_t>::max())
    return Result::Exhausted;
  Record next = record_;
  ++next.generation;
  next.candidate = candidate;
  Result result = Save(next);
  Wipe(&next, sizeof(next));
  if (result == Result::Ok) {
    generation = record_.generation;
    mode_ = Mode::Applying;
  }
  return result;
}

Result Broker::Applied(Owner owner, uint64_t generation, const State &verified) {
  Result result = Check(owner, generation);
  if (result != Result::Ok)
    return result;
  if (mode_ != Mode::Applying)
    return Result::NotReady;
  if (!Valid(verified) || !Equal(verified, record_.candidate))
    return Result::Invalid;
  mode_ = Mode::Applied;
  return Result::Ok;
}

Result Broker::Associated(Owner owner, uint64_t generation) {
  Result result = Check(owner, generation);
  if (result != Result::Ok)
    return result;
  if (mode_ != Mode::Applied || !record_.candidate.wifi.ssid_size)
    return Result::NotReady;
  mode_ = Mode::Associated;
  return Result::Ok;
}

Result Broker::IpReady(Owner owner, uint64_t generation) {
  Result result = Check(owner, generation);
  if (result != Result::Ok)
    return result;
  if (mode_ != Mode::Associated)
    return Result::NotReady;
  mode_ = Mode::Ready;
  return Result::Ok;
}

Result Broker::LinkLost(Owner owner, uint64_t generation) {
  Result result = Check(owner, generation);
  if (result != Result::Ok)
    return result;
  if (mode_ != Mode::Ready && mode_ != Mode::Associated)
    return Result::NotReady;
  mode_ = Mode::Applied;
  return Result::Ok;
}

Result Broker::DecideCommit(Owner owner, uint64_t generation) {
  Result result = Check(owner, generation);
  if (result != Result::Ok)
    return result;
  if (!ReadyToCommit())
    return Result::NotReady;
  Record next = record_;
  next.phase = Phase::Committed;
  result = Save(next);
  Wipe(&next, sizeof(next));
  if (result == Result::Ok)
    mode_ = Mode::Decided;
  return result;
}

Result Broker::FinishCommit(Owner owner, uint64_t generation, const State &verified) {
  Result result = Check(owner, generation);
  if (result != Result::Ok)
    return result;
  if (mode_ != Mode::Decided)
    return Result::NotReady;
  if (!Valid(verified) || !Equal(verified, record_.candidate))
    return Result::Invalid;
  mode_ = Mode::Recovering;
  return FinishRecovery(generation, verified);
}

Result Broker::BeginRollback(Owner owner, uint64_t generation) {
  Result result = Check(owner, generation);
  if (result != Result::Ok)
    return result;
  if (record_.phase != Phase::Prepared)
    return Result::NotReady;
  mode_ = Mode::Recovering;
  return Result::Ok;
}
} // namespace wifi_broker
