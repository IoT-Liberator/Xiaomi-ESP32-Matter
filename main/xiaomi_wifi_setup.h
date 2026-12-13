#pragma once

#include "wifi_broker.h"

namespace xiaomi_wifi_setup {
// Each transport supplies the station settings and, for BLE only, its registration.
// The account and network form one candidate. Keep the local LAN identity intact.
// Only BLE permits an unknown region (nullptr), retaining the radio policy offline.
inline bool Apply(wifi_broker::State &next, uint64_t account, int32_t gmt_offset_seconds,
                  const deployment_region::Entry *region) {
  auto &e = next.enrollment;
  e.account_uid = account;
  e.gmt_offset_seconds = gmt_offset_seconds;
  e.cloud_enabled = region != nullptr;
  if (region) {
    e.cloud_region = region->cloud;
    next.radio_country = region->radio;
  }
  return wifi_broker::Valid(next);
}
} // namespace xiaomi_wifi_setup
