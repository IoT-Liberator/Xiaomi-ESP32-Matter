#pragma once

#include "deployment_region.h"
#include <array>
#include <cstddef>
#include <cstdint>

// Portable transaction core. One serialized caller (eventually CHIP) owns this object.
// No callbacks, locks, network I/O, authentication or factory reads occur here.
namespace wifi_broker {
constexpr size_t kBlobSize = 512;
using Blob = std::array<uint8_t, kBlobSize>;

enum class Result { Ok, Missing, Invalid, Busy, Stale, NotReady, StorageError, Corrupt, Exhausted };
enum class Owner : uint8_t { None, Matter, Xiaomi };
enum class Phase : uint8_t { Steady, Prepared, Committed };
enum class FabricOperation : uint8_t { None, Add, Update, NetworkOnly };

// A versioned, explicitly supported logical policy; never memcpy wifi_config_t.
// A future IDF adapter MUST reject policy it cannot round-trip without loss.
struct Wifi {
  uint8_t ssid_size = 0, password_size = 0;
  std::array<uint8_t, 32> ssid{};
  std::array<uint8_t, 64> password{};
  uint8_t channel = 0;
  bool bssid_set = false;
  std::array<uint8_t, 6> bssid{};
  bool all_channel_scan = false, sort_by_signal = true;
  int8_t minimum_rssi = -127;
  uint8_t minimum_auth = 0; // Version 1: IDF OPEN=0 through WPA2_WPA3_PSK=7.
  bool pmf_capable = true, pmf_required = false;
  // Version 1: hunt-and-peck / hash-to-element / both (0..2), not ESP-IDF's values.
  uint8_t sae_pwe = 0;
  uint8_t failure_retries = 0;
  uint16_t listen_interval = 0;
};

struct Enrollment {
  uint64_t account_uid = 0;
  bool cloud_enabled = false;
  bool lan_token_present = false;
  std::array<uint8_t, 16> lan_token{};
  bool ble_registration_present = false;
  std::array<uint8_t, 12> ble_registration{};
  std::array<uint8_t, 2> cloud_region = deployment_region::Cloud;
  int32_t gmt_offset_seconds = 0;
  // No inferred account-bound flag, factory DID/PSK/MAC or transient bind key.
};

struct State {
  Wifi wifi;
  Enrollment enrollment;
  std::array<uint8_t, 2> radio_country = deployment_region::Radio;
};

struct Record {
  Phase phase = Phase::Steady;
  Owner owner = Owner::None;
  uint64_t generation = 0;
  State previous;
  State candidate;
  FabricOperation fabric_operation = FabricOperation::None;
  uint8_t fabric_index = 0;
};

/* Returns a concrete deployment-policy diagnostic, or nullptr when compatible. */
const char *RegionMismatch(const State &state);
bool Valid(const State &state);
bool Equal(const State &left, const State &right);
bool Encode(const Record &record, Blob &blob);
bool Decode(const Blob &blob, Record &record);
void Wipe(void *memory, size_t size);
/* What a factory reset takes from an enrollment: the account, the Cloud switch, the BLE
 * registration and the time offset. Keeps the Cloud region of the unit; the LAN token is
 * replaced by the caller (RenewToken). */
void ForgetOwner(Enrollment &enrollment);
/* A LAN token the LAN service accepts: neither all zero nor all 0xff (erased flash). */
bool UsableToken(const std::array<uint8_t, 16> &token);
/* The new LAN token of a factory reset: `draw` fills 16 bytes from the hardware RNG. Returns
 * false when no usable token different from the old one came out of a few draws. */
bool RenewToken(Enrollment &enrollment, void (*draw)(void *buffer, size_t size));

class Storage {
public:
  virtual ~Storage() = default;
  virtual Result Read(Blob &blob) = 0;
  // Atomic old/new blob replacement is a backend requirement, not a core guarantee.
  // Any error is potentially durable: callers must recover, never guess rollback.
  virtual Result Write(const Blob &blob) = 0;
};

class Broker {
public:
  explicit Broker(Storage &storage) : storage_(storage) {}
  ~Broker();
  Broker(const Broker &) = delete;
  Broker &operator=(const Broker &) = delete;

  // Boot-only. Missing storage bootstraps exactly once. Invalid existing storage
  // never falls back to factory data. Stop services/callbacks before opening.
  Result Open(const State &bootstrap);
  const State *RecoveryTarget() const;
  // The adapter must first restore + verify the full target while consumers are
  // quiesced. An intact matching snapshot alone is NOT proof of network readiness.
  Result FinishRecovery(uint64_t generation, const State &verified);
  const State *CommittedState() const;
  uint64_t Generation() const { return record_.generation; }
  Owner CurrentOwner() const { return record_.owner; }
  bool Blocked() const { return mode_ == Mode::Blocked; }
  Phase DurablePhase() const { return record_.phase; }
  FabricOperation Operation() const { return record_.fabric_operation; }
  uint8_t FabricIndex() const { return record_.fabric_index; }
  bool ReadyToCommit() const;
  Result BindFabric(uint8_t index, FabricOperation operation);
  Result ReplaceCandidate(const State &candidate, uint64_t &generation);

  // Lease before ANY staging/configuration mutation. A failed prepare acquires
  // nothing; a storage error blocks admission until a boot-style recovery.
  Result Prepare(Owner owner, const State &candidate, bool matter_failsafe_fully_disarmed,
                 uint64_t &generation);
  Result Applied(Owner owner, uint64_t generation, const State &verified);
  Result Associated(Owner owner, uint64_t generation);
  Result IpReady(Owner owner, uint64_t generation);
  Result LinkLost(Owner owner, uint64_t generation);
  // Only an authenticated, checked finalization path may call DecideCommit.
  // No Cloud-online / BLE-auth result is an implicit account-binding decision.
  Result DecideCommit(Owner owner, uint64_t generation);
  Result FinishCommit(Owner owner, uint64_t generation, const State &verified);
  Result BeginRollback(Owner owner, uint64_t generation);
  /* The Cloud's unbind: ForgetOwner on the committed state, outside any transaction. Keeps the
   * network, the LAN token and the region. Busy while a transaction or a recovery is open. */
  Result ForgetAccount();
  /* The holder of the LAN token names the account: account, region with its radio country, time
   * offset and the Cloud switch. Keeps the network, the token and the BLE registration. */
  Result SetAccount(uint64_t account, const deployment_region::Entry &region, int32_t gmt_offset);
  // An owner-authorized Matter command may install the primary LAN token only when none exists.
  // This is a steady-state journal update, separate from Wi-Fi/fabric transactions.
  Result ProvisionLanToken(const std::array<uint8_t, 16> &token);
  // Clear both station snapshots while retaining the enrollment and radio policy.
  Result ForgetNetwork();
  // Rollback shares FinishRecovery and keeps its journal until verification.

private:
  enum class Mode {
    Closed,
    Recovering,
    Idle,
    Applying,
    Applied,
    Associated,
    Ready,
    Decided,
    Blocked
  };
  Result Check(Owner owner, uint64_t generation) const;
  Result Save(const Record &record);
  Storage &storage_;
  Record record_{};
  Mode mode_ = Mode::Closed;
  bool open_attempted_ = false;
};
} // namespace wifi_broker
