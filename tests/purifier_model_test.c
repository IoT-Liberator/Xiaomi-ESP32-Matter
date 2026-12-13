#include "purifier_model.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
// The default full scale is the MCU's top speed: favorite 14 (2150 rpm, read 2147-2155) is 100%.
static void test_top_speed(void) {
  purifier_calibration_t c = {2150, 38000, 0};
  purifier_snapshot_t s = {.link_ok = true, .power = {true, 1}, .rpm = {true, 2155}};
  purifier_estimate_t e = purifier_estimate(&c, &s);
  assert(e.valid && e.percent == 100 && e.speed == 15 && e.power_mw == 38000);
  s.rpm.value = 2147;
  assert(purifier_estimate(&c, &s).percent == 100);
  s.rpm.value = 1510;
  assert(purifier_estimate(&c, &s).percent == 70);
}
static void test_estimate(void) {
  purifier_calibration_t c = {3000, 38000, 0};
  purifier_snapshot_t s = {.link_ok = true, .power = {true, 1}, .rpm = {true, 1500}};
  assert(purifier_calibration_valid(&c));
  purifier_estimate_t e = purifier_estimate(&c, &s);
  assert(e.valid && e.percent == 50 && e.speed == 8 && e.noise_index == 50 && e.power_mw == 19000);
  s.rpm.value = 3000;
  assert(purifier_estimate(&c, &s).power_mw == 38000);
  s.rpm.value = 6000;
  assert(purifier_estimate(&c, &s).percent == 100);
  s.rpm.value = 1;
  assert(purifier_estimate(&c, &s).percent == 1);
  s.rpm.value = 0;
  assert(purifier_estimate(&c, &s).speed == 0);
  c.standby_power_mw = 1000;
  assert(purifier_estimate(&c, &s).power_mw == 1000);
  s.rpm.value = 1500;
  assert(purifier_estimate(&c, &s).power_mw == 19500);
  s.power.value = 0;
  e = purifier_estimate(&c, &s);
  assert(e.power_mw == 1000 && e.percent == 50); // Coasting rotor remains visible.
  s.rpm.valid = false;
  assert(!purifier_estimate(&c, &s).valid);
  s.rpm.valid = true;
  s.power.valid = false;
  assert(!purifier_estimate(&c, &s).valid);
  s.power.valid = true;
  s.link_ok = false;
  assert(!purifier_estimate(&c, &s).valid);
  s.link_ok = true;
  s.rpm.value = NAN;
  assert(!purifier_estimate(&c, &s).valid);
  s.rpm.value = -1;
  assert(!purifier_estimate(&c, &s).valid);
  assert(!purifier_estimate(NULL, &s).valid && !purifier_estimate(&c, NULL).valid);
  c.full_rpm = 99;
  assert(!purifier_calibration_valid(&c));
  c.full_rpm = 10001;
  assert(!purifier_calibration_valid(&c));
  c.full_rpm = 3000;
  c.full_power_mw = 0;
  assert(!purifier_calibration_valid(&c));
  c.full_power_mw = 100001;
  assert(!purifier_calibration_valid(&c));
  c.full_power_mw = 1;
  assert(!purifier_calibration_valid(&c));
}
static void test_pm(void) {
  assert(purifier_air_quality(-1) == 0 && purifier_air_quality(NAN) == 0 &&
         purifier_air_quality(601) == 0);
  assert(purifier_air_quality_region(5, 0) == 1 && purifier_air_quality_region(9.0f, 1) == 1);
  assert(purifier_air_quality_region(9.1f, 1) == 2 && purifier_air_quality_region(35.4f, 1) == 2);
  assert(purifier_air_quality_region(35.5f, 1) == 3 && purifier_air_quality_region(55.5f, 1) == 4);
  assert(purifier_air_quality_region(125.5f, 1) == 5 &&
         purifier_air_quality_region(225.5f, 1) == 6);
  assert(purifier_air_quality_region(NAN, 1) == 0 && purifier_air_quality_region(-1, 1) == 0 &&
         purifier_air_quality_region(601, 1) == 0 && purifier_air_quality_region(1, 2) == 0);
  float limits[] = {5, 15, 50, 90, 140};
  assert(purifier_air_quality(0) == 1 && purifier_air_quality(600) == 6);
  for (unsigned i = 0; i < 5; ++i) {
    assert(purifier_air_quality(limits[i]) == i + 1);
    assert(purifier_air_quality(limits[i] + 0.49f) == i + 1);
    assert(purifier_air_quality(limits[i] + 0.5f) == i + 2);
  }
  assert(purifier_external_step(NAN, 0) == 0 && purifier_external_step(-1, 0) == 0 &&
         purifier_external_step(601, 0) == 0);
  float thresholds[] = {15, 35, 55, 125, 225};
  uint8_t steps[] = {1, 3, 6, 9, 12, 15};
  for (unsigned i = 0; i < 5; ++i) {
    assert(purifier_external_step(thresholds[i], 0) == steps[i]);
    assert(purifier_external_step(thresholds[i] + 1, 0) == steps[i + 1]);
    assert(purifier_external_step(thresholds[i] + 2, steps[i]) == steps[i]);
    assert(purifier_external_step(thresholds[i] + 3, steps[i]) == steps[i + 1]);
    assert(purifier_external_step(thresholds[i] - 2, steps[i + 1]) == steps[i + 1]);
    assert(purifier_external_step(thresholds[i] - 3, steps[i + 1]) == steps[i]);
  }
  assert(purifier_external_step(0, 1) == 1 && purifier_external_step(600, 15) == 15);
}
static void test_average(void) {
  purifier_average_t a = {0};
  float mean, peak;
  assert(!purifier_average_get(&a, &mean, &peak));
  for (unsigned i = 0; i < 60; ++i)
    purifier_average_push(&a, 1999 + i * 1002, true, i);
  assert(purifier_average_get(&a, &mean, &peak) && fabsf(mean - 29.5f) < 0.01f && peak == 59);
  assert(!purifier_average_get(&a, NULL, &peak) && !purifier_average_get(&a, &mean, NULL));
  purifier_average_push(&a, 1999 + 59 * 1002, true, 500);
  assert(a.count == 60 && purifier_average_get(&a, &mean, &peak) && peak == 59);
  purifier_average_push(&a, 1999 + 60 * 1002, true, 60);
  assert(purifier_average_get(&a, &mean, &peak) && mean == 30.5f && peak == 60);
  purifier_average_push(&a, 70000, true, 7);
  assert(a.count == 1);
  purifier_average_push(&a, 71000, false, 7);
  assert(a.count == 0);
  purifier_average_push(&a, 72000, true, NAN);
  assert(a.count == 0);
  purifier_average_push(&a, 72000, true, -1);
  assert(a.count == 0);
  purifier_average_push(&a, 72000, true, 601);
  assert(a.count == 0);
  purifier_average_push(&a, UINT32_MAX - 500, true, 1);
  purifier_average_push(&a, 499, true, 2);
  assert(a.count == 2);
}
static void test_energy(void) {
  purifier_energy_t e = {0};
  for (uint32_t i = 0; i <= 3600; ++i)
    purifier_energy_tick(&e, i * 1000, true, 38000);
  assert(e.milliwatt_ms / 3600000ULL == 38000 &&
         e.covered_ms == 3600000); // 38 W * 1 h = 38,000 mWh.
  uint64_t before = e.milliwatt_ms;
  purifier_energy_tick(&e, 3607000, true, 38000);
  assert(e.milliwatt_ms == before);
  purifier_energy_tick(&e, 3608000, false, 38000);
  purifier_energy_tick(&e, 3609000, true, 38000);
  assert(e.milliwatt_ms == before);
  purifier_energy_tick(&e, 3610000, true, 0);
  assert(e.milliwatt_ms == before + 19000000);
  memset(&e, 0, sizeof(e));
  purifier_energy_tick(&e, UINT32_MAX - 500, true, 1000);
  purifier_energy_tick(&e, 499, true, 1000);
  assert(e.milliwatt_ms == 1000000);
}
static void test_schedule(void) {
  uint32_t rule = 0x81000000u | (2u << 11) | (1u << 14) | 480;
  assert(purifier_schedule_valid(0) && !purifier_schedule_matches(0, 0, 0));
  assert(purifier_schedule_valid(rule) && purifier_schedule_matches(rule, 0, 480));
  assert(!purifier_schedule_matches(rule, 1, 480) && !purifier_schedule_matches(rule, 0, 481));
  assert(!purifier_schedule_matches(rule, 7, 480) && !purifier_schedule_matches(rule, 0, 1440));
  assert(!purifier_schedule_matches(rule & 0x7fffffffu, 0, 480));
  for (unsigned i = 15; i <= 23; ++i)
    assert(!purifier_schedule_valid(rule | (1u << i)));
  assert(!purifier_schedule_valid(0x80000000u));
  assert(!purifier_schedule_valid(0x81000000u | 1440));
  assert(!purifier_schedule_valid(0x81000000u | (5u << 11)));
}
static void test_automation_feedback(void) {
  purifier_sample_t off = {true, 0}, on = {true, 1}, missing = {0};
  assert(!purifier_unexpected_change(off, on, on, true)); // Expected scheduled On readback.
  assert(purifier_unexpected_change(on, off, on, true)); // Physical Off during same pending window.
  assert(purifier_unexpected_change(off, on, off, true));
  assert(purifier_unexpected_change(off, on, on, false)); // Expired expectation.
  assert(!purifier_unexpected_change(missing, on, on, true));
  assert(!purifier_unexpected_change(on, missing, on, true));
  assert(!purifier_unexpected_change(on, on, off, true));
  assert(purifier_unexpected_change(off, on, missing, true));
  purifier_schedule_clock_t c = {0};
  assert(!purifier_schedule_due(&c, false, 0));
  assert(!purifier_schedule_due(&c, true, 100)); // First synced minute never fires.
  assert(!purifier_schedule_due(&c, true, 100));
  assert(purifier_schedule_due(&c, true, 101));
  assert(purifier_schedule_due(&c, true, 101)); // Busy queue: retry same minute.
  c.pending = false;                            // Command accepted.
  assert(!purifier_schedule_due(&c, true, 101));
  assert(!purifier_schedule_due(&c, true, 99)); // Clock correction/DST fall-back.
  assert(!purifier_schedule_due(&c, true, 101));
  assert(purifier_schedule_due(&c, true, 160)); // No catch-up to intermediate jobs.
  assert(!purifier_schedule_due(&c, false, 0));
  assert(!purifier_schedule_due(&c, true, 160)); // Recovery never repeats the job.
  assert(purifier_schedule_due(&c, true, 161));
  purifier_energy_t e = {.milliwatt_ms = UINT64_MAX - 10};
  purifier_energy_tick(&e, 1000, true, 100000);
  purifier_energy_tick(&e, 2000, true, 100000);
  assert(e.milliwatt_ms == UINT64_MAX);
}
int main(void) {
  test_estimate();
  test_top_speed();
  test_pm();
  test_average();
  test_energy();
  test_schedule();
  test_automation_feedback();
  puts("purifier_model tests passed");
}
