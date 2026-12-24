#include "purifier_model.h"
#include <math.h>
#include <string.h>

bool purifier_calibration_valid(const purifier_calibration_t *c) {
  return c && c->full_rpm >= 100 && c->full_rpm <= 10000 && c->full_power_mw > 0 &&
         c->full_power_mw <= 100000 && c->standby_power_mw <= c->full_power_mw;
}
purifier_estimate_t purifier_estimate(const purifier_calibration_t *c,
                                      const purifier_snapshot_t *s) {
  purifier_estimate_t e = {0};
  if (!purifier_calibration_valid(c) || !s || !s->link_ok || !s->power.valid || !s->rpm.valid ||
      s->rpm.value < 0 || !isfinite(s->rpm.value))
    return e;
  e.valid = true;
  double ratio = fmin(s->rpm.value / c->full_rpm, 1.0);
  e.percent = (uint8_t)lround(ratio * 100);
  if (s->rpm.value > 0 && e.percent == 0)
    e.percent = 1;
  e.speed = purifier_percent_to_speed(e.percent);
  e.noise_index = e.percent;
  e.power_mw =
      c->standby_power_mw +
      (s->power.value ? (uint32_t)lround(ratio * (c->full_power_mw - c->standby_power_mw)) : 0);
  return e;
}
uint8_t purifier_air_quality(float pm25) {
  if (!isfinite(pm25) || pm25 < 0 || pm25 > PURIFIER_PM_MAX)
    return 0;
  /* Application policy: round half-up to the whole-unit EEA band table. */
  unsigned rounded = (unsigned)floorf(pm25 + 0.5f);
  const unsigned limits[] = {5, 15, 50, 90, 140};
  for (unsigned i = 0; i < 5; ++i)
    if (rounded <= limits[i])
      return i + 1;
  return 6;
}
uint8_t purifier_air_quality_region(float pm25, uint8_t region) {
  if (!region)
    return purifier_air_quality(pm25);
  if (region != 1 || !isfinite(pm25) || pm25 < 0 || pm25 > PURIFIER_PM_MAX)
    return 0;
  unsigned tenths = (unsigned)floorf(pm25 * 10);
  const unsigned limits[] = {90, 354, 554, 1254, 2254};
  for (unsigned i = 0; i < 5; ++i)
    if (tenths <= limits[i])
      return i + 1;
  return 6;
}
void purifier_average_push(purifier_average_t *a, uint32_t ms, bool valid, float value) {
  uint32_t second = ms;
  if (!valid || !isfinite(value) || value < 0 || value > PURIFIER_PM_MAX) {
    memset(a, 0, sizeof(*a));
    return;
  }
  if (a->started && second - a->second < 500)
    return;
  if (a->started && second - a->second > 1500) {
    a->count = 0;
    a->index = 0;
  }
  a->started = true;
  a->second = second;
  a->samples[a->index] = value;
  a->index = (a->index + 1) % PURIFIER_AVERAGE_SECONDS;
  if (a->count < PURIFIER_AVERAGE_SECONDS)
    ++a->count;
}
bool purifier_average_get(const purifier_average_t *a, float *mean, float *peak) {
  if (a->count != PURIFIER_AVERAGE_SECONDS || !mean || !peak)
    return false;
  double sum = 0;
  *peak = 0;
  for (unsigned i = 0; i < a->count; ++i) {
    sum += a->samples[i];
    if (a->samples[i] > *peak)
      *peak = a->samples[i];
  }
  *mean = sum / a->count;
  return true;
}
void purifier_energy_tick(purifier_energy_t *e, uint32_t now, bool valid, uint32_t mw) {
  uint32_t delta = now - e->last_ms;
  /* Trapezoidal integration; never bridge scheduler/data gaps longer than 5 seconds. */
  if (valid && e->previous_valid && delta <= 5000) {
    uint64_t increment = ((uint64_t)e->last_power_mw + mw) * delta / 2;
    e->milliwatt_ms =
        increment > UINT64_MAX - e->milliwatt_ms ? UINT64_MAX : e->milliwatt_ms + increment;
    e->covered_ms += delta;
  }
  e->last_ms = now;
  e->last_power_mw = mw;
  e->previous_valid = valid;
}
uint8_t purifier_external_step(float pm25, uint8_t previous) {
  if (!isfinite(pm25) || pm25 < 0 || pm25 > PURIFIER_PM_MAX)
    return 0;
  const float limits[] = {15, 35, 55, 125, 225};
  static const uint8_t of_12[] = {1, 3, 5, 7, 10, 12}, of_15[] = {1, 3, 6, 9, 12, 15};
  const uint8_t *steps = PURIFIER_LEVELS == 12 ? of_12 : of_15;
  unsigned band = 0;
  while (band < 5 && pm25 > limits[band])
    ++band;
  for (unsigned i = 0; i < 6; ++i) {
    if (previous != steps[i])
      continue;
    if (band > i && pm25 <= limits[i] + 2)
      return previous;
    if (band < i && pm25 >= limits[i - 1] - 2)
      return previous;
  }
  return steps[band];
}
bool purifier_schedule_valid(uint32_t rule) {
  if (rule == 0)
    return true;
  return !(rule & 0x00ff8000u) && (rule & 0x7f000000u) && (rule & 0x7ffu) < 1440 &&
         ((rule >> 11) & 7) <= 4 && (PURIFIER_HAS_MANUAL || ((rule >> 11) & 7) != 3);
}
bool purifier_schedule_matches(uint32_t rule, uint8_t weekday, uint16_t minute) {
  return purifier_schedule_valid(rule) && (rule >> 31) && weekday < 7 && minute < 1440 &&
         (rule & (1u << (24 + weekday))) && (rule & 0x7ffu) == minute;
}

bool purifier_unexpected_change(purifier_sample_t before, purifier_sample_t after,
                                purifier_sample_t target, bool target_pending) {
  if (!before.valid || !after.valid || before.value == after.value)
    return false;
  return !target_pending || !target.valid || target.value != after.value;
}
bool purifier_schedule_due(purifier_schedule_clock_t *clock, bool valid, uint64_t minute) {
  if (!valid) {
    clock->ready = false;
    clock->pending = false;
    return false;
  }
  if (!clock->ready) {
    if (minute > clock->high_water)
      clock->high_water = minute;
    clock->ready = true;
    return false;
  }
  if (minute < clock->high_water)
    return false;
  if (minute > clock->high_water) {
    clock->high_water = minute;
    clock->pending = true;
  }
  return clock->pending;
}
