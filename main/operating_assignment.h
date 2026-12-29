#pragma once
#include "autocurve_state.h"

namespace operating_profiles {
constexpr uint8_t SleepProfileBase = 16;

// Commands and reads address the same slot. The caller has validated the scenario.
template <class State> inline auto &profile_slot(State &s, uint8_t scenario) {
  if (scenario == AUTOCURVE_SCENARIO_SLEEP)
    return s.night;
  return scenario == AUTOCURVE_SCENARIO_AWAY ? s.away : s.home;
}

inline autocurve_assignment_t assignment(const autocurve_state_t &s, uint8_t scenario) {
  return {scenario, profile_slot(s, scenario)};
}

inline uint8_t profile_id(autocurve_assignment_t profile) {
  return profile.scenario == AUTOCURVE_SCENARIO_SLEEP ? SleepProfileBase + profile.index
                                                      : profile.index;
}

inline autocurve_assignment_t selected(const autocurve_state_t &s) {
  const auto set = autocurve_desired_set(s.f_away, s.f_night);
  return assignment(s, autocurve_scenario(set, s.f_away));
}
inline bool same(autocurve_assignment_t a, autocurve_assignment_t b) {
  return a.scenario == b.scenario && a.index == b.index;
}
} // namespace operating_profiles
