#pragma once

#include "rvc_softap_udp.h"

// Device side of the UID form of miIO.config_router. The AP provider owns
// peer authentication and supplies a fresh setup key for this association
// only. A LAN enrollment, a BLE registration and a setup key are distinct.
namespace rvc_softap::miio {
class Session {
public:
  Session() = default;
  Session(const Session &) = delete;
  Session &operator=(const Session &) = delete;
  ~Session() { End(); }

  bool Begin(uint64_t did, const std::array<uint8_t, 16> &setup_key,
             deployment_region::Code region);
  // Only for the peer this session was established with. Successful
  // submission consumes the session, even on a subsequent radio failure.
  provider::Result Exchange(uint32_t now, uint8_t *packet, size_t received, size_t capacity,
                            size_t &reply, Offer &verified);
  void End();

private:
  uint64_t did_ = 0;
  std::array<uint8_t, 16> key_{};
  deployment_region::Code region_{};
};
} // namespace rvc_softap::miio
