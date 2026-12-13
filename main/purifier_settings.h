#pragma once
#include "purifier_model.h"
namespace purifier_settings {
struct State {
  // Full scale: the MCU's top speed, 2150 rpm (favorite 14, High); 38 W there (Xiaomi's rating).
  purifier_calibration_t calibration{2150, 38000, 0};
  uint32_t rules[PURIFIER_SCHEDULE_SLOTS]{};
  uint8_t air_policy = 0;
};
const State &get();
bool init();
bool set_calibration(const purifier_calibration_t &value);
bool set_rule(unsigned slot, uint32_t value);
bool set_air_policy(uint8_t value);
bool reset_preferences();
} // namespace purifier_settings
