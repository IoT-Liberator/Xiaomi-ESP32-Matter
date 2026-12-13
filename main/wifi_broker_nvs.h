#pragma once
#include "wifi_broker.h"

namespace wifi_broker {
// Lives where the storage map puts the journal. Constructing this object performs no I/O.
// Must not be activated until migration, station and Matter finalization adapters exist.
class NvsStorage final : public Storage {
public:
  Result Read(Blob &blob) override;
  Result Write(const Blob &blob) override;
  // 512-byte blob needs 16 data entries + chunk/index metadata + namespace.
  // Reserve an additional full 126-entry page for replacement/reclamation.
  // This conservative preflight is NOT a reservation against other NVS users.
  static constexpr size_t kRequiredAvailableEntries = (kBlobSize + 31) / 32 + 4 + 126;
};
} // namespace wifi_broker
