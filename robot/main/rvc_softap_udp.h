#pragma once
#include "rvc_softap_radio.h"
#include <cstddef>
#include <cstdint>

// All calls run on the CHIP task. The provider owns the pairing protocol and
// authentication. It must not block or retain references to these buffers.
namespace rvc_softap::provider {
struct Endpoint {
  uint32_t ipv4;
  uint16_t port;
}; // Host order, like the listening port returned by Settings.

enum class Result { Ignore, Reply, Authorized };

bool Settings(wifi_ap_config_t &ap, uint16_t &port);
void Joined();
void Left(); // Forget all peer-specific state, including incomplete exchanges.

// Replace packet in place for a reply. Only Authorized can hand a verified
// offer to the broker. Any immediate reply acknowledges transport only.
Result Exchange(const Endpoint &peer, uint8_t *packet, size_t received, size_t capacity,
                size_t &reply, Offer &verified);

// Refused also covers an authorized offer whose reply could not be sent.
// Staged precedes radio shutdown. Committed or RolledBack arrives after Left,
// with no AP socket available, when the station transaction finishes.
void Report(Outcome outcome);
} // namespace rvc_softap::provider
