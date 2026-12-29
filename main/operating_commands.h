#pragma once
// Operating Profiles revision 1. Decode a complete Invoke before editing the candidate record.
// The caller owns authorization, locking, persistence and notification of the MCU link.
#include "operating_assignment.h"
#include <lib/core/TLVReader.h>
#include <protocols/interaction_model/StatusCode.h>

namespace operating_profiles {
namespace commands {
using chip::Protocols::InteractionModel::Status;
using chip::TLV::TLVReader;
enum : uint32_t {
  SetProfile = 0,
  SetContext = 1,
  SetParticleResponse = 2,
  SetContextRule = 3,
  SetStartUpContext = 4,
};

// Context tags are unique and may arrive in either order. The only optional fields are
// SetContext's flags, at least one of which must be present.
template <class Decode>
inline Status fields(TLVReader &r, unsigned count, bool optional, Decode decode) {
  using namespace chip::TLV;
  TLVType outer;
  if (r.GetType() != kTLVType_Structure || r.EnterContainer(outer) != CHIP_NO_ERROR)
    return Status::InvalidCommand;
  unsigned seen = 0;
  CHIP_ERROR err;
  while ((err = r.Next()) == CHIP_NO_ERROR) {
    auto tag = r.GetTag();
    unsigned i = TagNumFromTag(tag);
    if (!IsContextTag(tag) || i >= count || (seen & (1u << i)))
      return Status::InvalidCommand;
    seen |= 1u << i;
    Status status = decode(i);
    if (status != Status::Success)
      return status;
  }
  if (err != CHIP_END_OF_TLV || r.ExitContainer(outer) != CHIP_NO_ERROR || !seen ||
      (!optional && seen != (1u << count) - 1))
    return Status::InvalidCommand;
  return Status::Success;
}

inline Status scalar(CHIP_ERROR err) {
  if (err == CHIP_NO_ERROR)
    return Status::Success;
  return err == CHIP_ERROR_INVALID_INTEGER_VALUE ? Status::ConstraintError : Status::InvalidCommand;
}

inline Status rule(TLVReader &r, uint32_t &packed) {
  if (r.GetType() == chip::TLV::kTLVType_Null) {
    packed = 0;
    return Status::Success;
  }
  autocurve_rule_t body{};
  uint16_t *numbers[] = {&body.days, &body.minute, &body.away, &body.night};
  Status status = fields(r, 5, false, [&](unsigned i) {
    return scalar(i == 0 ? r.Get(body.enabled) : r.Get(*numbers[i - 1]));
  });
  if (status != Status::Success)
    return status;
  return autocurve_rule_pack(&body, &packed) ? Status::Success : Status::ConstraintError;
}
} // namespace commands

inline chip::Protocols::InteractionModel::Status apply(uint32_t command, chip::TLV::TLVReader &r,
                                                       autocurve_state_t &next, uint64_t mark,
                                                       bool &changed) {
  using namespace commands;
  changed = false;
  if (command > SetStartUpContext)
    return Status::UnsupportedCommand;
  uint16_t value[2] = {};
  bool flags[2] = {next.f_away, next.f_night};
  int8_t offset = 0;
  uint32_t packed = 0;
  Status status = fields(r, 2, command == SetContext, [&](unsigned i) {
    if (command == SetContext)
      return scalar(r.Get(flags[i]));
    if (i == 1 && command == SetParticleResponse)
      return scalar(r.Get(offset));
    if (i == 1 && command == SetContextRule)
      return rule(r, packed);
    return scalar(r.Get(value[i]));
  });
  if (status != Status::Success)
    return status;

  switch (command) {
  case SetProfile: {
    const unsigned scenario = value[0];
    const unsigned profile = value[1];
    const bool sleep = scenario == AUTOCURVE_SCENARIO_SLEEP;
    if (scenario > AUTOCURVE_SCENARIO_SLEEP ||
        (sleep ? profile < SleepProfileBase || profile > SleepProfileBase + AUTOCURVE_NIGHT_BALANCED
               : profile > AUTOCURVE_DAY_CUSTOM))
      return Status::ConstraintError;
    uint8_t &field = profile_slot(next, scenario);
    const uint8_t index = sleep ? profile - SleepProfileBase : profile;
    changed = field != index;
    field = index;
    break;
  }
  case SetContext:
    if (flags[0] != next.f_away) {
      next.f_away = flags[0];
      next.t_away = mark;
      changed = true;
    }
    if (flags[1] != next.f_night) {
      next.f_night = flags[1];
      next.t_night = mark;
      changed = true;
    }
    break;
  case SetParticleResponse: {
    uint8_t gamma = 0;
    while (gamma < AUTOCURVE_GAMMA_STEPS && autocurve_gamma_table[gamma] != value[0])
      ++gamma;
    if (gamma == AUTOCURVE_GAMMA_STEPS || offset < -20 || offset > 40 || offset % 5)
      return Status::ConstraintError;
    const uint8_t index = (offset + 20) / 5;
    changed = next.gamma_index != gamma || next.offset_index != index;
    next.gamma_index = gamma;
    next.offset_index = index;
    break;
  }
  case SetContextRule:
    if (value[0] >= AUTOCURVE_SLOTS)
      return Status::ConstraintError;
    changed = next.ctx[value[0]] != packed;
    next.ctx[value[0]] = packed;
    return Status::Success;
  default: // SetStartUpContext
    for (auto &v : value) {
      if (v > 3)
        return Status::ConstraintError;
      if (v == 3)
        v = AUTOCURVE_POLICY_NULL;
    }
    changed = next.sou_away != value[0] || next.sou_night != value[1];
    next.sou_away = value[0];
    next.sou_night = value[1];
    return Status::Success;
  }
  // One revision per changed set, including when both flags or both parameters changed.
  if (changed)
    autocurve_revise(&next, false);
  return Status::Success;
}
} // namespace operating_profiles
