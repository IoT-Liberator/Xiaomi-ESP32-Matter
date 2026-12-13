#pragma once

#include "wifi_broker.h"
#include <cstring>
#include <optional>

namespace rvc {
namespace wb = wifi_broker;

// RVC bench only. The driver owns STA in RAM. The sole persistent station
// record stays in Matter KVS and is written by the authenticated SDK hook.
// No factory data, enrollment, or stock credentials are imported.
class StationSetup {
  class VolatileStorage final : public wb::Storage {
    wb::Blob bytes{};
    bool present = false;

  public:
    wb::Result Read(wb::Blob &out) override {
      if (!present)
        return wb::Result::Missing;
      out = bytes;
      return wb::Result::Ok;
    }
    wb::Result Write(const wb::Blob &in) override {
      bytes = in;
      present = true;
      return wb::Result::Ok;
    }
    void Clear() {
      wb::Wipe(bytes.data(), bytes.size());
      present = false;
    }
  };

  static constexpr wb::Owner owner = wb::Owner::Matter;
  static constexpr wb::Result ok = wb::Result::Ok;
  VolatileStorage storage;
  std::optional<wb::Broker> broker;
  uint64_t generation = 0;
  wb::State selected{};

public:
  ~StationSetup() { Clear(); }
  bool Active() const { return broker.has_value(); }
  void Clear() {
    broker.reset();
    storage.Clear();
    wb::Wipe(&selected, sizeof(selected));
    generation = 0;
  }

  // Called before touching the radio, under the same CHIP lock as the
  // commissioning callbacks. J1 is available only on an empty station.
  bool Begin(const wb::State &candidate) {
    if (Active() || !candidate.wifi.ssid_size)
      return false;
    wb::State empty{};
    broker.emplace(storage);
    if (broker->Open(empty) != ok || broker->FinishRecovery(broker->Generation(), empty) != ok ||
        broker->Prepare(owner, candidate, true, generation) != ok) {
      Clear();
      return false;
    }
    selected = candidate;
    return true;
  }
  bool Applied(const wb::State &actual) {
    return Active() && broker->Applied(owner, generation, actual) == ok;
  }
  void Link(bool connected) {
    if (Active()) {
      if (connected)
        broker->Associated(owner, generation);
      else
        broker->LinkLost(owner, generation);
    }
  }
  bool Addressed() {
    return Active() && (broker->ReadyToCommit() || broker->IpReady(owner, generation) == ok);
  }
  // The SDK validates CASE/fabric membership before calling this hook.
  bool Bind(uint8_t index, uint8_t operation, const wb::State &actual) {
    return Active() && wb::Equal(selected, actual) &&
           broker->BindFabric(index, static_cast<wb::FabricOperation>(operation)) == ok;
  }
  bool CanFinish(const wb::State &actual) const {
    return Active() && broker->FabricIndex() && broker->ReadyToCommit() &&
           wb::Equal(selected, actual);
  }
  // The KVS is authoritative. Leave the existing binding intact if its
  // write fails, so a new prepare for the same operation remains valid.
  bool Finish(const wb::State &actual) {
    if (!CanFinish(actual) || broker->DecideCommit(owner, generation) != ok ||
        broker->FinishCommit(owner, generation, actual) != ok)
      return false;
    Clear();
    return true;
  }
};
} // namespace rvc
