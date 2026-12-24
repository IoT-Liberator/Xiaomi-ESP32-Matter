#pragma once
#include "purifier_sample.h"
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define PURIFIER_AVERAGE_SECONDS 60
/* The highest valid PM2.5 in ug/m3: publication, classifiers, the bound sensor and EP2's
 * MaxMeasuredValue. 1000 in the image whose MCU runs this project's firmware (main/CMakeLists.txt).
 */
#ifndef PURIFIER_PM_MAX
#if PURIFIER_UNIFIED
#define PURIFIER_PM_MAX (PURIFIER_ZA1 ? 600 : 1000)
#else
#define PURIFIER_PM_MAX 600
#endif
#endif
#define PURIFIER_SCHEDULE_SLOTS 4
/* Provisional user-approved linear model. No acoustic dB calibration is assumed. */
typedef struct {
  uint16_t full_rpm;
  uint32_t full_power_mw, standby_power_mw;
} purifier_calibration_t;
typedef struct {
  bool valid;
  uint8_t percent, speed, noise_index;
  uint32_t power_mw;
} purifier_estimate_t;
bool purifier_calibration_valid(const purifier_calibration_t *c);
purifier_estimate_t purifier_estimate(const purifier_calibration_t *c,
                                      const purifier_snapshot_t *s);
/* PM2.5-only instantaneous categories based on EEA 2024/17 bands; not regulatory AQI. */
uint8_t purifier_air_quality(float pm25);
uint8_t purifier_air_quality_region(float pm25, uint8_t region);
typedef struct {
  float samples[PURIFIER_AVERAGE_SECONDS];
  unsigned count, index;
  uint32_t second;
  bool started;
} purifier_average_t;
void purifier_average_push(purifier_average_t *a, uint32_t ms, bool valid, float value);
bool purifier_average_get(const purifier_average_t *a, float *mean, float *peak);
typedef struct {
  uint64_t milliwatt_ms, covered_ms;
  uint32_t last_ms, last_power_mw;
  bool previous_valid;
} purifier_energy_t;
void purifier_energy_tick(purifier_energy_t *e, uint32_t now, bool valid, uint32_t mw);
/* External-auto requested step, 1..15, with a 2 ug/m3 hysteresis band. */
uint8_t purifier_external_step(float pm25, uint8_t previous_step);
/* Rule layout: enable bit31, weekdays Mon..Sun bits24..30, minute bits0..10,
   mode0..4 bits11..13, power bit14. Other bits must be zero. */
bool purifier_schedule_valid(uint32_t rule);
bool purifier_schedule_matches(uint32_t rule, uint8_t weekday, uint16_t minute);
/* Observed changes only match our command when the changed field equals its target. */
bool purifier_unexpected_change(purifier_sample_t before, purifier_sample_t after,
                                purifier_sample_t target, bool target_pending);
typedef struct {
  uint64_t high_water;
  bool ready, pending;
} purifier_schedule_clock_t;
/* Caller consumes pending only after enqueue success, manual hold or no matching rule. */
bool purifier_schedule_due(purifier_schedule_clock_t *clock, bool valid, uint64_t minute);
#ifdef __cplusplus
}
#endif
