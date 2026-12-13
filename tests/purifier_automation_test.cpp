#include "purifier_automation.h"
#include <cassert>
struct IO final : PurifierAutomationIO {
  bool source = true, busy = false, accepts = true, readback = false;
  double mode = 2;
  uint32_t updated = 0, reference = 90002;
  unsigned speeds = 0, modes = 0, rules = 0;
  uint8_t last_speed = 0, last_mode = 0;
  bool PM(float *value) override { *value = 40; return source; }
  bool RequestsPending() override { return busy; }
  bool ReadMode(double &out, uint32_t &ms, uint32_t &clock) override {
    out=mode; ms=updated; clock=reference; return readback;
  }
  bool ApplyMode(uint8_t value) override { ++modes; last_mode=value; return accepts; }
  bool ApplySpeed(uint8_t value) override { ++speeds; last_speed=value; return accepts; }
  bool ApplyPowerMode(bool on, uint8_t value) override {
    assert(on); ++rules; last_mode=value; return accepts;
  }
};
static purifier_snapshot_t healthy() {
  purifier_snapshot_t s{};
  s.link_ok=true; s.power={true,1}; s.mode={true,0}; s.favorite={true,0}; s.fault={true,0};
  return s;
}
int main() {
  uint32_t rules[4]{};
  IO io;
  PurifierAutomation c(io);
  auto s=healthy(); c.observe(s,0);
  assert(!c.select_mode(5,0));
  io.source=false; assert(!c.select_mode(4,0));
  io.source=true; io.accepts=false; assert(!c.select_mode(1,0));
  io.accepts=true; assert(c.select_mode(1,0) && !c.external_enabled());
  assert(c.select_mode(4,0));
  c.tick(30000,false,0,rules);
  assert(io.speeds==1 && c.external_enabled());
  s.mode.value=2; s.favorite.value=io.last_speed-1;
  c.observe(s,30001); c.tick(30001,false,0,rules);
  assert(c.external_enabled() && io.speeds==1);
  s.power.value=0; c.observe(s,30002);
  assert(!c.external_enabled()); // Observed manual control wins.
  s=healthy(); c.observe(s,60000); assert(c.select_mode(4,60000));
  c.tick(60000,false,0,rules); c.tick(75001,false,0,rules);
  assert(!c.external_enabled()); // Missing write readback times out.
  c.observe(s,90000); assert(c.select_mode(4,90000));
  io.source=false; io.readback=false; unsigned before=io.modes;
  c.tick(90000,false,0,rules); assert(io.modes==before+1 && io.last_mode==0);
  assert(c.diagnostic(90000)==PurifierAutomation::State::FallbackPending);
  io.readback=true; io.mode=0; io.updated=89999;
  c.tick(90001,false,0,rules); assert(c.external_enabled()); // Old readback is insufficient.
  io.updated=90001; c.tick(90002,false,0,rules); assert(!c.external_enabled());
  // Fresh fallback readback can arrive after tick's earlier scheduling clock.
  io.source=true; assert(c.select_mode(4,95000)); io.source=false;
  io.updated=95001; io.reference=95001;
  c.tick(95000,false,0,rules); assert(!c.external_enabled());
  io.source=true; assert(c.select_mode(4,100000)); io.source=false; io.readback=false;
  c.tick(100000,false,0,rules); c.tick(115000,false,0,rules); c.tick(130000,false,0,rules);
  c.tick(145000,false,0,rules);
  assert(c.diagnostic(145000)==PurifierAutomation::State::FallbackFailed);
  c.manual(145000); assert(c.diagnostic(145000)==PurifierAutomation::State::Disabled);
  // Schedules skip initialization, retry a busy queue only within the due minute,
  // and choose the first matching slot. A manual hold consumes a due occurrence.
  IO schedule_io; PurifierAutomation scheduler(schedule_io); scheduler.observe(healthy(),0);
  rules[0]=0xff000000u | (1u<<14) | (2u<<11) | 1u;
  rules[1]=0xff000000u | (1u<<14) | (1u<<11) | 1u;
  scheduler.tick(0,true,0,rules); assert(schedule_io.rules==0);
  schedule_io.busy=true; scheduler.tick(60000,true,1,rules); assert(schedule_io.rules==0);
  schedule_io.busy=false; scheduler.tick(60001,true,1,rules);
  assert(schedule_io.rules==1 && schedule_io.last_mode==2);
  scheduler.tick(60002,true,1,rules); scheduler.tick(60003,true,0,rules);
  assert(schedule_io.rules==1);
  rules[0]=(rules[0]&~2047u)|2u;
  scheduler.manual(60004); scheduler.tick(120000,true,2,rules);
  scheduler.tick(2000000,true,2,rules); assert(schedule_io.rules==1);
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
  assert(context.select_mode(4, 0) && context.external_enabled());
  quiet.mode.value = 1;
  context.observe(quiet, 30000, true);
  assert(context.external_enabled());
  quiet.mode.value = 2;
  context.observe(quiet, 40000);
  assert(!context.external_enabled());
}
