#pragma once
#include "rvc_values.h"
#include "xiaomi_property_report.h"

namespace rvc_rpc {
// The UART engine already holds the scalar values. Keep no second telemetry cache.
inline bool sample(void *, size_t index, XiaomiPropertyReport::Value &out) {
  miot_property_t property;
  if (!rvc_spec_report_at(index, &out.siid, &out.piid) || !cached(out.siid, out.piid, property))
    return false;
  static_assert(sizeof(out.json) >= sizeof(property.value));
  strcpy(out.json, property.value);
  return true;
}
} // namespace rvc_rpc
