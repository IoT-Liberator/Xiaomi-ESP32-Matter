#pragma once
#include "air_bridge.h"

namespace air_action {
enum Action : uint8_t { Cancel, Compare, Details, Show, Local, Participate };
struct Request {
  uint8_t action;
  uint64_t node;
  uint16_t endpoint;
};

// The invoking fabric comes solely from the CASE subject.
template <class Resolve> bool dispatch(const Request &request, uint8_t fabric, Resolve resolve) {
  if (!fabric || request.action > Participate)
    return false;
  uint8_t slot = 0;
  if (request.action == Show) {
    if (!resolve(fabric, request.node, request.endpoint, &slot))
      return false;
  } else if (request.node || request.endpoint)
    return false;
  if (request.action >= Local)
    return air_bridge_participate(request.action == Participate);
  return air_bridge_present(request.action, slot);
}
} // namespace air_action
