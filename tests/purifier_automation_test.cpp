#include "air_bridge.h"
#include "purifier_automation.h"
#include <cassert>
struct IO final : PurifierAutomationIO {
  bool busy = false, accepts = true;
  air_mode_t negotiated = AIR_LOCAL_ONLY;
  bool opted_in = false;
  bool Participate(bool enabled) override {
    if (negotiated != AIR_COOPERATIVE)
      return false;
    opted_in = enabled;
    return true;
  }
  unsigned modes = 0, rules = 0;
  uint8_t last_mode = 0;
  bool RequestsPending() override { return busy; }
  bool ApplyMode(uint8_t value) override {
    ++modes;
    last_mode = value;
    return accepts;
  }
  bool ApplyPowerMode(bool on, uint8_t value) override {
    assert(on);
    ++rules;
    last_mode = value;
    return accepts;
  }
};
static purifier_snapshot_t healthy() {
  purifier_snapshot_t s{};
  s.link_ok = true;
  s.power = {true, 1};
  s.mode = {true, 0};
  s.favorite = {true, 0};
  s.fault = {true, 0};
  return s;
}
int main() {
  uint32_t rules[4]{};
  IO aware;
  PurifierAutomation native(aware);
  aware.negotiated = AIR_PENDING;
  assert(!native.select_mode(4, 0));
  aware.negotiated = AIR_COOPERATIVE;
  assert(native.select_mode(4, 0) && aware.opted_in);
  native.observe(healthy(), 0);
  rules[0] = 0xff000000u | (1u << 14) | (2u << 11) | 1u;
  native.tick(0, true, 0, rules);
  native.tick(60000, true, 1, rules); // Manual mode selection suppresses this schedule.
  rules[0] = 0;
  assert(!aware.modes && !aware.rules);
  assert(native.select_mode(0, 60001) && !aware.opted_in);
  assert(aware.modes == 1 && aware.last_mode == 0);
  aware.negotiated = AIR_LOCAL_ONLY;
  assert(!native.select_mode(4, 60002) && !aware.opted_in);
  assert(!native.select_mode(5, 60003));
  aware.accepts = false;
  assert(!native.select_mode(1, 60004));
  // Scheduled participation is independent of power and speed.
  IO policy;
  policy.negotiated = AIR_COOPERATIVE;
  PurifierAutomation scheduled_policy(policy);
  scheduled_policy.observe(healthy(), 0);
  rules[0] = 0xff000000u | (1u << 14) | (4u << 11) | 1u;
  rules[1] = 0xff000000u | (4u << 11) | 2u;
  scheduled_policy.tick(0, true, 0, rules);
  scheduled_policy.tick(60000, true, 1, rules);
  assert(policy.opted_in && !policy.modes && !policy.rules);
  scheduled_policy.tick(120000, true, 2, rules);
  assert(!policy.opted_in && !policy.modes && !policy.rules);
  // Schedules skip initialization, retry a busy queue only within the due minute,
  // and choose the first matching slot. A manual hold consumes a due occurrence.
  IO schedule_io;
  PurifierAutomation scheduler(schedule_io);
  scheduler.observe(healthy(), 0);
  rules[0] = 0xff000000u | (1u << 14) | (2u << 11) | 1u;
  rules[1] = 0xff000000u | (1u << 14) | (1u << 11) | 1u;
  scheduler.tick(0, true, 0, rules);
  assert(schedule_io.rules == 0);
  schedule_io.busy = true;
  scheduler.tick(60000, true, 1, rules);
  assert(schedule_io.rules == 0);
  schedule_io.busy = false;
  scheduler.tick(60001, true, 1, rules);
  assert(schedule_io.rules == 1 && schedule_io.last_mode == 2);
  scheduler.tick(60002, true, 1, rules);
  scheduler.tick(60003, true, 0, rules);
  assert(schedule_io.rules == 1);
  rules[0] = (rules[0] & ~2047u) | 2u;
  scheduler.manual(60004);
  scheduler.tick(120000, true, 2, rules);
  scheduler.tick(2000000, true, 2, rules);
  assert(schedule_io.rules == 1);
  auto running = healthy();
  assert(purifier_operational_state(&running) == 1);
  auto pm = healthy();
  pm.fault = {true, 3};
  assert(purifier_operational_state(&pm) == static_cast<uint16_t>(0x100 + 3));
  auto open = healthy();
  open.door_open = true;
  assert(purifier_operational_state(&open) == PURIFIER_DOOR_OPEN);
  auto open_off = open;
  open_off.power = {true, 0};
  assert(purifier_operational_state(&open_off) == PURIFIER_DOOR_OPEN);
  auto open_fault = open;
  open_fault.fault = {true, 2};
  assert(purifier_operational_state(&open_fault) == static_cast<uint16_t>(0x100 + 2));
  auto closed_off = healthy();
  closed_off.power = {true, 0};
  assert(purifier_operational_state(&closed_off) == 0);
  IO door_io;
  PurifierAutomation door(door_io);
  uint32_t door_rules[4]{};
  door_rules[0] = 0xff000000u | (1u << 14) | (2u << 11) | 1u;
  door.observe(open, 0);
  door.tick(0, true, 0, door_rules);
  door.tick(60000, true, 1, door_rules);
  assert(door_io.rules == 0);
  door.observe(running, 60000);
  door.tick(60001, true, 1, door_rules);
  assert(door_io.rules == 1 && door_io.last_mode == 2);
  // A mode switched by the Auto curve's contexts is not manual; a panel press still is.
  IO context_io;
  PurifierAutomation context(context_io);
  auto quiet = healthy();
  context.observe(quiet, 0);
  context.tick(0, true, 0, door_rules);
  quiet.mode.value = 1;
  context.observe(quiet, 30000, true);
  context.tick(60000, true, 1, door_rules);
  assert(context_io.rules == 1);
  quiet.mode.value = 0;
  context.observe(quiet, 70000);
  door_rules[0] = (door_rules[0] & ~2047u) | 2u;
  context.tick(120000, true, 2, door_rules);
  assert(context_io.rules == 1);
}
