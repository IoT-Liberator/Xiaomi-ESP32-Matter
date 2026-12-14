#pragma once
#include "purifier_model.h"
#include "purifier_profile.h"
namespace purifier_settings {
struct State {
  // Simulator RPM follows the highest Favorite entry. Electrical estimates use
  // the same illustrative 38 W reference until explicitly calibrated.
#if PURIFIER_MEB1
  purifier_calibration_t calibration{1700, 38000, 0};
#elif PURIFIER_MB5
  purifier_calibration_t calibration{2000, 38000, 0};
#elif PURIFIER_VB4
  purifier_calibration_t calibration{1650, 38000, 0};
#else
  purifier_calibration_t calibration{2150, 38000, 0};
#endif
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
