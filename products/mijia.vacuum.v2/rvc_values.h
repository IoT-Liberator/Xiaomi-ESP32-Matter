#pragma once
#include "rvc_spec.h"
#include <cstring>
extern "C" {
#include "miot_uart.h"
}

namespace rvc_rpc {
// Normalize the two boolean settings and the published uint8 mop flag. The
// engine accepts both numeric and boolean spellings from the external MCU.
inline bool cached(uint16_t siid, uint16_t piid, miot_property_t &out) {
  miot_cache_entry_t entry{};
  entry.property.siid = siid;
  entry.property.piid = piid;
  uint32_t now;
  bool ready;
  miot_uart_snapshot(&entry, 1, &now, &ready);
  if (!ready || now - entry.updated_ms >= 180000 || !rvc_spec_report(&entry.property))
    return false;
  out = entry.property;
  if ((siid == 4 && piid == 1) || (siid == 12 && piid == 2))
    strcpy(out.value, !strcmp(out.value, "true") || !strcmp(out.value, "1") ? "true" : "false");
  if (siid == 16 && piid == 1)
    strcpy(out.value, !strcmp(out.value, "true") || !strcmp(out.value, "1") ? "1" : "0");
  return true;
}

} // namespace rvc_rpc
