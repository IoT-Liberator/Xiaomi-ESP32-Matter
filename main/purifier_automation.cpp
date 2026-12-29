#include "purifier_automation.h"
bool PurifierAutomation::apply_rule(uint32_t rule, uint64_t now) {
  uint8_t mode = (rule >> 11) & 7;
  bool on = rule & (1u << 14);
  if (mode == 4)
    return io.Participate(on);
  if (!io.ApplyPowerMode(on, mode))
    return false;
  expected_until_ms = now + 20000;
  expected = {};
  expected.power = {true, on ? 1.0 : 0.0};
  expected.mode = {true, static_cast<double>(mode)};
  return true;
}
void PurifierAutomation::tick(uint64_t now, bool valid, uint64_t minute, const uint32_t *rules) {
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
void PurifierAutomation::manual(uint64_t now) {
  manual_until_ms = now + 30 * 60000;
  expected_until_ms = 0;
  expected = {};
}
bool PurifierAutomation::select_mode(uint8_t mode, uint64_t now) {
  if (!PURIFIER_HAS_MANUAL && mode == 3)
    return false;
  if (mode > 4)
    return false;
  if (mode == 4) {
    if (!io.Participate(true))
      return false;
  } else {
    if (!io.ApplyMode(mode))
      return false;
    if (mode == 0)
      io.Participate(false);
  }
  manual(now);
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
