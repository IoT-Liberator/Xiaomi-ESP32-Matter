#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
// The regions one image serves (docs/XIAOMI_CLOUD.md, "Regions"). A region is the two characters
// the provisioning names for the account's Cloud server; the OTS host and the radio country
// follow from it and from nothing else. A region outside this table has no host: nothing is
// sent anywhere for it.
namespace deployment_region {
using Code = std::array<uint8_t, 2>;
struct Entry {
  Code cloud, radio;
};
// The first entry is the default: a unit without a region in its record.
inline constexpr Entry Table[] = {
    {{{'d', 'e'}}, {{'R', 'O'}}}, {{{'i', '2'}}, {{'I', 'N'}}}, {{{'r', 'u'}}, {{'0', '1'}}},
    {{{'s', 'g'}}, {{'0', '1'}}}, {{{'u', 's'}}, {{'U', 'S'}}},
};
inline constexpr Code Radio = Table[0].radio;
inline constexpr Code Cloud = Table[0].cloud;
inline constexpr char HostSuffix[] = ".ots.io.mi.com";
inline constexpr size_t HostSize = sizeof(Code) + sizeof(HostSuffix);
inline constexpr char Unknown[] = "Regional policy: no such Cloud region";
inline constexpr char Mismatch[] = "Regional policy: radio country is not the Cloud region's";

inline const Entry *Find(const Code &cloud) {
  for (const auto &entry : Table)
    if (entry.cloud == cloud)
      return &entry;
  return nullptr;
}
/* "<region>.ots.io.mi.com", or an empty string and false for a region without a host. */
inline bool Host(const Code &cloud, char (&out)[HostSize]) {
  out[0] = 0;
  if (!Find(cloud))
    return false;
  memcpy(out, cloud.data(), cloud.size());
  memcpy(out + cloud.size(), HostSuffix, sizeof(HostSuffix));
  return true;
}
} // namespace deployment_region
