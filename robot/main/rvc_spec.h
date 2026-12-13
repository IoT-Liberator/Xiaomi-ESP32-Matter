#pragma once

#include "miot_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/* mijia.vacuum.v2, released MIoT instance v1. A local read is handled by
 * the Wi-Fi application. It must not be queued for the MCU. */
enum {
  RVC_SPEC_LOCAL = 1u << 0,
  RVC_SPEC_READ = 1u << 1,
  RVC_SPEC_WRITE = 1u << 2,
  RVC_SPEC_REPORT = 1u << 3,
  RVC_SPEC_EVENT = 1u << 4
};

/* Zero indicates a property absent from this profile. */
uint8_t rvc_spec_access(uint16_t siid, uint16_t piid);
#if RVC_XIAOMI_CLOUD
/* Stable indices for the shared reporter. False skips a non-scalar or local slot. */
bool rvc_spec_report_at(size_t index, uint16_t *siid, uint16_t *piid);
#endif
/* GET and ACTION have no input value. For ACTION, piid is the action id. */
bool rvc_spec_request(miot_operation_t op, const miot_property_t *p);
bool rvc_spec_report(const miot_property_t *p);
bool rvc_spec_event(uint16_t siid, uint16_t eiid, const miot_property_t *args, size_t count);

#ifdef __cplusplus
}
#endif
