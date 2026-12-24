#pragma once

#include "purifier_profile.h"

/* Native SIID, PIID pairs in the companion's crates/profiles/src/wire.rs, one row for a model.
 * 0,0 means an absent snapshot field and is never polled. */
typedef struct {
  uint8_t siid, piid;
} purifier_address_t;
typedef struct {
  purifier_address_t power, fault, mode, preset, pm25, humidity, temperature, filter_life,
      filter_hours, buzzer, lock, rpm, brightness, favorite, door, units;
  /* What only some controllers have. */
  purifier_address_t target_rpm, filter_days, ionizer;
} purifier_wire_t;

// clang-format off
#define PURIFIER_WIRE_MB3                                                                          \
  {{2, 2}, {2, 1},  {2, 5}, {2, 4},   {3, 6},  {3, 7},   {3, 8},  {4, 3}, {4, 5}, {5, 1},          \
   {7, 1}, {10, 8}, {6, 1}, {10, 10}, {15, 5}, {15, 12}, {10, 9}, {0, 0}, {0, 0}}
#define PURIFIER_WIRE_MEB1                                                                         \
  {{2, 1}, {2, 2}, {2, 4},  {2, 5},  {3, 4}, {3, 1},  {3, 7}, {4, 1}, {4, 3}, {6, 1},              \
   {8, 1}, {9, 1}, {13, 2}, {14, 1}, {0, 0}, {15, 1}, {0, 0}, {0, 0}, {2, 6}}
#define PURIFIER_WIRE_MB5                                                                          \
  {{2, 1}, {2, 2}, {2, 4},  {2, 5}, {3, 4}, {3, 1},  {3, 7}, {4, 1}, {4, 3}, {6, 1},               \
   {8, 1}, {9, 1}, {13, 2}, {9, 5}, {9, 6}, {14, 1}, {9, 4}, {4, 4}, {2, 6}}
#define PURIFIER_WIRE_VB4 PURIFIER_WIRE_MB5
#define PURIFIER_WIRE_ZA1                                                                          \
  {{2, 1}, {2, 2},   {2, 5}, {0, 0},   {3, 6}, {3, 7},  {3, 8}, {4, 3}, {4, 5}, {5, 1},            \
   {7, 1}, {10, 11}, {6, 1}, {10, 10}, {0, 0}, {16, 1}, {0, 0}, {0, 0}, {0, 0}}
// clang-format on

#if PURIFIER_UNIFIED
#ifdef __cplusplus
extern "C" {
#endif
extern const purifier_wire_t purifier_wires[PURIFIER_IDS];
#ifdef __cplusplus
}
#endif
#define PURIFIER_WIRE (purifier_wires[purifier_id])
#else
#if purifier_id == PURIFIER_ID_MEB1
static const purifier_wire_t purifier_wire = PURIFIER_WIRE_MEB1;
#elif purifier_id == PURIFIER_ID_MB5 || purifier_id == PURIFIER_ID_VB4
static const purifier_wire_t purifier_wire = PURIFIER_WIRE_MB5;
#elif purifier_id == PURIFIER_ID_ZA1
static const purifier_wire_t purifier_wire = PURIFIER_WIRE_ZA1;
#else
static const purifier_wire_t purifier_wire = PURIFIER_WIRE_MB3;
#endif
#define PURIFIER_WIRE purifier_wire
#endif

/* Two values each, for an initializer or two arguments. */
#define PURIFIER_AT(field) PURIFIER_WIRE.field.siid, PURIFIER_WIRE.field.piid
#define PURIFIER_POWER PURIFIER_AT(power)
#define PURIFIER_FAULT PURIFIER_AT(fault)
#define PURIFIER_MODE PURIFIER_AT(mode)
#define PURIFIER_PRESET PURIFIER_AT(preset)
#define PURIFIER_PM25 PURIFIER_AT(pm25)
#define PURIFIER_HUMIDITY PURIFIER_AT(humidity)
#define PURIFIER_TEMPERATURE PURIFIER_AT(temperature)
#define PURIFIER_FILTER_LIFE PURIFIER_AT(filter_life)
#define PURIFIER_FILTER_HOURS PURIFIER_AT(filter_hours)
#define PURIFIER_BUZZER PURIFIER_AT(buzzer)
#define PURIFIER_LOCK PURIFIER_AT(lock)
#define PURIFIER_RPM PURIFIER_AT(rpm)
#define PURIFIER_BRIGHTNESS PURIFIER_AT(brightness)
#define PURIFIER_FAVORITE PURIFIER_AT(favorite)
#define PURIFIER_DOOR PURIFIER_AT(door)
#define PURIFIER_UNITS PURIFIER_AT(units)
#define PURIFIER_TARGET_RPM PURIFIER_AT(target_rpm)
#define PURIFIER_FILTER_DAYS PURIFIER_AT(filter_days)
#define PURIFIER_IONIZER PURIFIER_AT(ionizer)
