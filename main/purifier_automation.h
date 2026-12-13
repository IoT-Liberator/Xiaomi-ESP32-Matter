#pragma once
#include "purifier_model.h"
class PurifierAutomationIO {
public:
  virtual ~PurifierAutomationIO() = default;
  virtual bool PM(float *value) = 0;
  virtual bool RequestsPending() = 0;
  virtual bool ReadMode(double &mode, uint32_t &updated_ms, uint32_t &reference_ms) = 0;
  virtual bool ApplyMode(uint8_t mode) = 0;
  virtual bool ApplySpeed(uint8_t speed) = 0;
  virtual bool ApplyPowerMode(bool on, uint8_t mode) = 0;
};
/* Explicit controller state, independent of clusters, NVS, UART and wall clocks. */
class PurifierAutomation {
public:
  explicit PurifierAutomation(PurifierAutomationIO &adapter) : io(adapter) {}
  /* `context_mode`: the reported mode came from a context switch of the Auto curve, which is
   * never a manual change (docs/AUTO_CURVE.md, "Switching Auto and Sleep", rule 7). */
  void observe(const purifier_snapshot_t &snapshot, uint64_t now, bool context_mode = false);
  void tick(uint64_t now, bool local_time_valid, uint64_t local_minute, const uint32_t *rules);
  void manual(uint64_t now);
  bool select_mode(uint8_t mode, uint64_t now);
  bool external_enabled() const { return external_auto; }
  enum class State : uint8_t { Disabled, Active, FallbackPending, FallbackFailed };
  State diagnostic(uint64_t now) const;

private:
  PurifierAutomationIO &io;
  purifier_snapshot_t latest{}, expected{};
  purifier_schedule_clock_t schedule_clock{};
  bool external_auto = false, external_pending = false, external_applied = false;
  uint8_t requested_step = 0, fallback_attempts = 0;
  bool fallback_pending = false;
  uint64_t fallback_attempt_ms = 0;
  uint64_t last_control_ms = 0, manual_until_ms = 0, expected_until_ms = 0;
  bool apply_rule(uint32_t rule, uint64_t now);
  void schedule_tick(uint64_t now, bool valid, uint64_t minute, const uint32_t *rules);
  void external_tick(uint64_t now);
};
