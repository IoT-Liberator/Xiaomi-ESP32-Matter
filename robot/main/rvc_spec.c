#include "rvc_spec.h"

#include <string.h>

/* Raw MIoT units. No assumptions about the time or area units in service 9
 * or conversion of the two brush counters into a common unit. */
enum {
  Local = RVC_SPEC_LOCAL | RVC_SPEC_READ,
  Read = RVC_SPEC_READ | RVC_SPEC_REPORT,
  Config = Read | RVC_SPEC_WRITE
};
enum { Unsigned, Boolean, String };
typedef struct {
  uint8_t siid, piid, access, kind;
  uint32_t minimum, maximum;
} Property;

static const Property properties[] = {
    {1, 1, Local, String, 0, 0}, // Manufacturer, model, serial, firmware revision
    {1, 2, Local, String, 0, 0},
    {1, 3, Local, String, 0, 0},
    {1, 4, Local, String, 0, 0},
    {2, 1, Read, Unsigned, 1, 6}, // Status
    {2, 2, Read, Unsigned, 0, 12}, // Fault
    {2, 4, Config, Unsigned, 1, 3}, // Mode
    {2, 5, Config, Unsigned, 1, 3}, // Water
    {2, 6, Config, Unsigned, 0, 3}, // Fan
    {3, 1, Read, Unsigned, 0, 100}, // Battery
    {3, 2, Read, Unsigned, 0, 2}, // Charging
    {4, 1, Config, Boolean, 0, 1}, // Alarm
    {4, 2, Config, Unsigned, 0, 100}, // Volume
    {7, 1, RVC_SPEC_REPORT | RVC_SPEC_EVENT, String, 0, 0}, // Map points
    {8, 1, RVC_SPEC_WRITE, Unsigned, 0, 4}, // Direction
    {9, 1, Read, Unsigned, 0, UINT16_MAX}, // Current area, time
    {9, 2, Read, Unsigned, 0, UINT16_MAX},
    {9, 3, Read, Unsigned, 0, UINT32_MAX}, // Lifetime area, time, count
    {9, 4, Read, Unsigned, 0, UINT32_MAX},
    {9, 5, Read, Unsigned, 0, UINT16_MAX},
    {9, 6, RVC_SPEC_EVENT, String, 0, 0}, // Clean record
    {11, 1, Read, Unsigned, 0, 100}, // Filter
    {11, 2, Read, Unsigned, 0, 18000},
    {12, 1, Config, Unsigned, 0, 8}, // Language
    {12, 2, Config, Boolean, 0, 1}, // Do not disturb
    {14, 1, Read, Unsigned, 0, 100}, // Brush
    {14, 2, Read, Unsigned, 0, 18000},
    {15, 1, Read, Unsigned, 0, 100}, // Second brush
    {15, 2, Read, Unsigned, 0, 9000},
    {16, 1, Read, Boolean, 0, 1}, // Published uint8, tolerate boolean spellings too
    {16, 2, RVC_SPEC_EVENT, String, 0, 0}, // Log string
};

#if RVC_XIAOMI_CLOUD
bool rvc_spec_report_at(size_t index, uint16_t *siid, uint16_t *piid) {
  if (index >= sizeof properties / sizeof properties[0])
    return false;
  const Property *p = &properties[index];
  if (!(p->access & RVC_SPEC_REPORT) || p->kind == String)
    return false;
  *siid = p->siid;
  *piid = p->piid;
  return true;
}
#endif

static const Property *lookup(uint16_t siid, uint16_t piid) {
  for (size_t i = 0; i < sizeof properties / sizeof properties[0]; ++i)
    if (properties[i].siid == siid && properties[i].piid == piid)
      return &properties[i];
  return NULL;
}

uint8_t rvc_spec_access(uint16_t siid, uint16_t piid) {
  const Property *spec = lookup(siid, piid);
  return spec ? spec->access : 0;
}

static bool value_valid(const Property *spec, const miot_property_t *p) {
  const char *s = p->value;
  if (!*s || !memchr(s, 0, sizeof p->value))
    return false;
  if (spec->kind == String)
    return *s == '"' && miot_scalar_valid(s);
  if (spec->kind == Boolean && (!strcmp(s, "true") || !strcmp(s, "false")))
    return true;
  if (s[0] == '0' && s[1])
    return false;
  uint32_t value = 0;
  while (*s) {
    if (*s < '0' || *s > '9')
      return false;
    uint32_t digit = (uint32_t)(*s++ - '0');
    if (value > (UINT32_MAX - digit) / 10)
      return false;
    value = value * 10 + digit;
  }
  return value >= spec->minimum && value <= spec->maximum;
}

static bool action(uint16_t siid, uint16_t aiid) {
  switch (siid) {
  case 2:
    /* The published 2.a3 returns -4003 on 2.0.8 (robot/docs/RVC_MAPPING.md).
     * It is not an alias for 13.a1. */
    return aiid == 1 || aiid == 2;
  case 6:  // Identify
  case 11: // Reset consumable life
  case 14:
  case 15:
    return aiid == 1;
  case 13:
    return aiid == 1 || aiid == 2;
  default:
    return false;
  }
}

bool rvc_spec_request(miot_operation_t op, const miot_property_t *p) {
  if (!p)
    return false;
  if (op == MIOT_ACTION)
    return !p->value[0] && action(p->siid, p->piid);
  const Property *spec = lookup(p->siid, p->piid);
  if (!spec || (spec->access & RVC_SPEC_LOCAL))
    return false;
  if (op == MIOT_GET)
    return !p->value[0] && (spec->access & RVC_SPEC_READ);
  return op == MIOT_SET && (spec->access & RVC_SPEC_WRITE) && value_valid(spec, p);
}

bool rvc_spec_report(const miot_property_t *p) {
  if (!p)
    return false;
  const Property *spec = lookup(p->siid, p->piid);
  return spec && (spec->access & RVC_SPEC_REPORT) && value_valid(spec, p);
}

bool rvc_spec_event(uint16_t siid, uint16_t eiid, const miot_property_t *args, size_t count) {
  if (siid == 7 && eiid == 2) // Redraw map
    return count == 0;
  if (eiid != 1 || count != 1 || !args || args[0].siid != siid)
    return false;
  /* Each other event takes its service's single published argument:
   * map points (7.p1), current clean record (9.p6) or log (16.p2). */
  const Property *spec = lookup(siid, args[0].piid);
  return spec && (spec->access & RVC_SPEC_EVENT) && value_valid(spec, &args[0]);
}
