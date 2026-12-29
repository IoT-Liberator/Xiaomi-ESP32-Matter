#pragma once
// Operating Profiles revision 1. The CHIP encoder supplies the outer tag of each struct.
#include "operating_assignment.h"
#include <lib/core/TLVWriter.h>
#include <lib/support/CodeUtils.h>

namespace operating_profiles {
constexpr uint32_t ClusterId = 0xfff2fc01u;
constexpr uint32_t FeatureMap = 0x1f;
constexpr uint16_t Revision = 1;
enum Attribute : uint8_t {
  SupportedProfiles = 0,
  ProfileAssignments = 1,
  Context = 2,
  SelectedProfile = 3,
  ActiveProfile = 4,
  ApplicationState = 5,
  Pending = 6,
  ApplicationError = 7,
  ParticleResponse = 16,
  ContextRules = 32,
  StartUpContext = 33,
};
constexpr uint8_t Attributes[] = {SupportedProfiles, ProfileAssignments, Context,
                                  SelectedProfile,   ActiveProfile,      ApplicationState,
                                  Pending,           ApplicationError,   ParticleResponse,
                                  ContextRules,      StartUpContext};
constexpr bool is_list(uint8_t id) {
  return id == SupportedProfiles || id == ProfileAssignments || id == ContextRules;
}
struct Profile {
  const char *label;
  uint8_t id, tag;
};
constexpr Profile Catalog[] = {{"Standard", 0, 0}, {"Silent", 1, 1},   {"Sensitive", 2, 4},
                               {"Custom", 3, 6},   {"Classic", 16, 1}, {"Quiet", 17, 1},
                               {"Balanced", 18, 5}};

inline uint8_t policy(uint8_t v) { return v == AUTOCURVE_POLICY_NULL ? 3 : v; }

struct Value {
  static constexpr bool kIsFabricScoped = false;
  uint8_t attribute, index;
  const autocurve_state_t &state;
  autocurve_assignment_t applied;

  CHIP_ERROR Encode(chip::TLV::TLVWriter &w, chip::TLV::Tag tag) const {
    using namespace chip::TLV;
    TLVType outer, nested;
    ReturnErrorOnFailure(w.StartContainer(tag, kTLVType_Structure, outer));
    switch (attribute) {
    case SupportedProfiles: {
      const auto &p = Catalog[index];
      ReturnErrorOnFailure(w.Put(ContextTag(0), p.id));
      ReturnErrorOnFailure(w.PutString(ContextTag(1), p.label));
      ReturnErrorOnFailure(w.Put(ContextTag(2), uint8_t(p.id < SleepProfileBase ? 3 : 4)));
      ReturnErrorOnFailure(w.StartContainer(ContextTag(3), kTLVType_Array, nested));
      ReturnErrorOnFailure(w.Put(AnonymousTag(), p.tag));
      ReturnErrorOnFailure(w.EndContainer(nested));
      break;
    }
    case ProfileAssignments:
    case SelectedProfile:
    case ActiveProfile: {
      const auto profile = attribute == ActiveProfile     ? applied
                           : attribute == SelectedProfile ? selected(state)
                                                          : assignment(state, index);
      ReturnErrorOnFailure(w.Put(ContextTag(0), profile.scenario));
      ReturnErrorOnFailure(w.Put(ContextTag(1), profile_id(profile)));
      break;
    }
    case Context:
      ReturnErrorOnFailure(w.PutBoolean(ContextTag(0), state.f_away));
      ReturnErrorOnFailure(w.PutBoolean(ContextTag(1), state.f_night));
      break;
    case ParticleResponse:
      ReturnErrorOnFailure(w.Put(ContextTag(0), autocurve_gamma_table[state.gamma_index]));
      ReturnErrorOnFailure(w.Put(ContextTag(1), int8_t(5 * state.offset_index - 20)));
      break;
    case ContextRules: {
      const auto r = autocurve_rule_unpack(state.ctx[index]);
      ReturnErrorOnFailure(w.Put(ContextTag(0), index));
      ReturnErrorOnFailure(w.StartContainer(ContextTag(1), kTLVType_Structure, nested));
      ReturnErrorOnFailure(w.PutBoolean(ContextTag(0), r.enabled));
      ReturnErrorOnFailure(w.Put(ContextTag(1), uint8_t(r.days)));
      ReturnErrorOnFailure(w.Put(ContextTag(2), r.minute));
      ReturnErrorOnFailure(w.Put(ContextTag(3), uint8_t(r.away)));
      ReturnErrorOnFailure(w.Put(ContextTag(4), uint8_t(r.night)));
      ReturnErrorOnFailure(w.EndContainer(nested));
      break;
    }
    case StartUpContext:
      ReturnErrorOnFailure(w.Put(ContextTag(0), policy(state.sou_away)));
      ReturnErrorOnFailure(w.Put(ContextTag(1), policy(state.sou_night)));
      break;
    default:
      return CHIP_ERROR_INVALID_ARGUMENT;
    }
    return w.EndContainer(outer);
  }
};
} // namespace operating_profiles
