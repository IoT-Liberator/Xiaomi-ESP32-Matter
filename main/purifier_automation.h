#pragma once
#include "purifier_model.h"
class PurifierAutomationIO {
public:
  virtual ~PurifierAutomationIO() = default;
  virtual bool Participate(bool enabled) = 0;
  virtual bool RequestsPending() = 0;
  virtual bool ApplyMode(uint8_t mode) = 0;
  virtual bool ApplyPowerMode(bool on, uint8_t mode) = 0;
};
/* Explicit controller state, independent of clusters, NVS, UART and wall clocks. */
class PurifierAutomation {
public:
  explicit PurifierAutomation(PurifierAutomationIO &adapter) : io(adapter) {}
  /* `context_mode`: the reported mode came from a context switch of the Auto curve, which is
   * never a manual change (docs/AUTO_CURVE.md, "Switching between Auto and Sleep"). */
  void observe(const purifier_snapshot_t &snapshot, uint64_t now, bool context_mode = false);
  void tick(uint64_t now, bool local_time_valid, uint64_t local_minute, const uint32_t *rules);
  void manual(uint64_t now);
  bool select_mode(uint8_t mode, uint64_t now);

private:
  PurifierAutomationIO &io;
  purifier_snapshot_t latest{}, expected{};
  purifier_schedule_clock_t schedule_clock{};
  uint64_t manual_until_ms = 0, expected_until_ms = 0;
  bool apply_rule(uint32_t rule, uint64_t now);
};
