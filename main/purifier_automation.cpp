#include "purifier_automation.h"
bool PurifierAutomation::apply_rule(uint32_t rule, uint64_t now) {
  uint8_t mode = (rule >> 11) & 7;
  bool on = rule & (1u << 14);
  if (mode == 4 && on) {
    float pm;
    if (!io.PM(&pm))
      return false;
  }
  if (!io.ApplyPowerMode(on, mode == 4 ? 0 : mode))
    return false;
  expected_until_ms = now + 20000;
  expected = {};
  expected.power = {true, on ? 1.0 : 0.0};
  expected.mode = {true, static_cast<double>(mode == 4 ? 0 : mode)};
  fallback_pending = false;
  fallback_attempts = 0;
  external_auto = mode == 4 && on;
  external_pending = false;
  external_applied = false;
  requested_step = 0;
  return true;
}
void PurifierAutomation::schedule_tick(uint64_t now, bool valid, uint64_t minute,
                                       const uint32_t *rules) {
  // Skip the initial/recovery minute and all backward/repeated clock minutes.
  // Retry a busy queue within the current minute, without catching up missed jobs.
  if (!purifier_schedule_due(&schedule_clock, valid, minute))
    return;
  if (now < manual_until_ms) {
    schedule_clock.pending = false;
    return;
  }
  if (!latest.link_ok || !latest.fault.valid || latest.fault.value || latest.door_open ||
      io.RequestsPending())
    return;
  uint8_t weekday = (minute / 1440 + 5) % 7; // CHIP epoch Saturday, Monday=0.
  for (unsigned slot = 0; slot < PURIFIER_SCHEDULE_SLOTS; ++slot) {
    uint32_t rule = rules[slot];
    if (purifier_schedule_matches(rule, weekday, minute % 1440)) {
      if (apply_rule(rule, now))
        schedule_clock.pending = false;
      return; // Lowest numbered slot wins if times overlap.
    }
  }
  schedule_clock.pending = false;
}
void PurifierAutomation::external_tick(uint64_t now) {
  if (!external_auto)
    return;
  float pm;
  if (!io.PM(&pm))
    fallback_pending = true;
  if (fallback_pending) {
    double mode;
    uint32_t updated_ms, reference_ms;
    bool idle = !io.RequestsPending();
    if (idle && io.ReadMode(mode, updated_ms, reference_ms) && mode == 0 &&
        reference_ms - updated_ms < 180000u &&
        (!fallback_attempts ||
         static_cast<int32_t>(updated_ms - static_cast<uint32_t>(fallback_attempt_ms)) >= 0)) {
      external_auto = external_pending = external_applied = fallback_pending = false;
      return;
    }
    if (idle && latest.link_ok && latest.fault.valid && latest.fault.value == 0 &&
        !latest.door_open && fallback_attempts < 3 &&
        (!fallback_attempts || now - fallback_attempt_ms >= 15000) && io.ApplyMode(0)) {
      ++fallback_attempts;
      fallback_attempt_ms = now;
      expected = {};
      expected.mode = {true, 0};
      expected_until_ms = now + 20000;
    }
    return;
  }
  if (!latest.link_ok || !latest.power.valid || !latest.mode.valid || !latest.fault.valid ||
      latest.fault.value || latest.door_open || io.RequestsPending())
    return;
  if (!latest.power.value) {
    if (external_applied)
      manual(now);
    return;
  }
  if (external_pending) {
    if (latest.mode.value == 2 && latest.favorite.valid &&
        latest.favorite.value == requested_step - 1) {
      external_pending = false;
      external_applied = true;
    } else if (now - last_control_ms > 15000) {
      manual(now);
    }
    return;
  }
  if (external_applied && (latest.mode.value != 2 || !latest.favorite.valid ||
                           latest.favorite.value != requested_step - 1)) {
    manual(now);
    return;
  }
  uint8_t step = purifier_external_step(pm, requested_step);
  if (step && step != requested_step && now - last_control_ms >= 30000 && io.ApplySpeed(step)) {
    requested_step = step;
    last_control_ms = now;
    external_pending = true;
    expected_until_ms = now + 20000;
    expected = {};
    expected.power = {true, 1};
    expected.mode = {true, 2};
    expected.favorite = {true, static_cast<double>(step - 1)};
  }
}
void PurifierAutomation::manual(uint64_t now) {
  external_auto = external_pending = external_applied = fallback_pending = false;
  fallback_attempts = 0;
  requested_step = 0;
  manual_until_ms = now + 30 * 60000;
  expected_until_ms = 0;
  expected = {};
}
bool PurifierAutomation::select_mode(uint8_t mode, uint64_t now) {
  if (!PURIFIER_HAS_MANUAL && mode == 3)
    return false;
  if (mode < 4) {
    if (!io.ApplyMode(mode))
      return false;
    manual(now);
    return true;
  }
  if (mode != 4)
    return false;
  float pm;
  if (!io.PM(&pm))
    return false;
  manual(now);
  external_auto = true;
  return true;
}
void PurifierAutomation::observe(const purifier_snapshot_t &s, uint64_t now, bool context_mode) {
  auto unexpected = [this, now](purifier_sample_t before, purifier_sample_t after,
                                purifier_sample_t target) {
    return purifier_unexpected_change(before, after, target, now < expected_until_ms);
  };
  if (s.link_ok && (unexpected(latest.power, s.power, expected.power) ||
                    (!context_mode && unexpected(latest.mode, s.mode, expected.mode)) ||
                    unexpected(latest.favorite, s.favorite, expected.favorite) ||
                    unexpected(latest.preset, s.preset, expected.preset)))
    manual(now);
  latest = s;
}
void PurifierAutomation::tick(uint64_t now, bool valid, uint64_t minute, const uint32_t *rules) {
  external_tick(now);
  schedule_tick(now, valid, minute, rules);
}
PurifierAutomation::State PurifierAutomation::diagnostic(uint64_t now) const {
  return !external_auto      ? State::Disabled
         : !fallback_pending ? State::Active
         : (fallback_attempts >= 3 && now - fallback_attempt_ms >= 15000) || !latest.link_ok
             ? State::FallbackFailed
             : State::FallbackPending;
}
