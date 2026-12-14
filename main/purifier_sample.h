#pragma once
#include "purifier_profile.h"
#include <stdbool.h>
#include <stdint.h>
typedef struct {
  bool valid;
  double value;
} purifier_sample_t;
typedef struct {
  purifier_sample_t power, mode, preset, favorite, pm25, temperature, humidity, rpm;
  purifier_sample_t filter_life, filter_hours, child_lock, brightness, fault;
  bool link_ok;
  bool door_open; /* 15:5, false while unknown */
  uint32_t reference_ms;
} purifier_snapshot_t;
/* Matter OperationalState values used by the bridge: 0 stopped, 1 running,
 * 0x80 unknown, 0x100+n a stock fault number (1-5), PURIFIER_DOOR_OPEN the open filter door
 * (15:5), behind any fault. */
#define PURIFIER_DOOR_OPEN 0x106u
static inline uint16_t purifier_operational_state(const purifier_snapshot_t *s) {
  if (!s || !s->link_ok || !s->power.valid || !s->fault.valid)
    return 0x80;
  if (s->fault.value != 0)
    return (uint16_t)(0x100 + s->fault.value);
  if (s->door_open)
    return PURIFIER_DOOR_OPEN;
  if (s->power.value == 0)
    return 0;
  return 1;
}
static inline uint8_t purifier_speed_to_percent(uint8_t speed) {
  return speed > PURIFIER_LEVELS ? 0 : (uint8_t)((speed * 100u) / PURIFIER_LEVELS);
}
static inline uint8_t purifier_percent_to_speed(uint8_t percent) {
  return percent > 100 ? 0 : (uint8_t)((percent * PURIFIER_LEVELS + 99u) / 100u);
}
