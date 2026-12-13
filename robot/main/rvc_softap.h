#pragma once

#include "wifi_broker.h"
#include "xiaomi_wifi_setup.h"

// Adapter boundary on the CHIP task. The transport owns its authentication,
// peer lifetime and input buffers. No untrusted network frame reaches the
// broker. Closing a setup session also discards any pending offer.
namespace rvc_softap {
struct Offer {
  wifi_broker::Wifi wifi{};
  uint64_t account = 0;
  deployment_region::Code region{};
  int32_t gmt_offset_seconds = 0;
};

enum class Outcome { Refused, Staged, RolledBack, Committed };

// Implemented by the selected transport. Take returns a completed, authorized
// enrollment at most once. An association or a DHCP lease alone is insufficient.
bool Take(Offer &offer);
void Report(Outcome outcome);
void Deactivate();
void WifiEvent(int32_t id);
void IpEvent(int32_t id);
bool Configure(bool enabled);

inline bool Apply(const Offer &offer, wifi_broker::State &next) {
  const auto *region = deployment_region::Find(offer.region);
  if (!offer.wifi.ssid_size || !offer.account || !region || next.wifi.ssid_size ||
      next.enrollment.account_uid || next.enrollment.ble_registration_present)
    return false;
  next.wifi = offer.wifi;
  return xiaomi_wifi_setup::Apply(next, offer.account, offer.gmt_offset_seconds, region);
}
} // namespace rvc_softap
