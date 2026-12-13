#include "autocurve_matter.h"
#include <string.h>

typedef struct {
  const char *name, *tag;
  uint8_t number;
} endpoint_t;

/* EP6 to EP12, in order. */
static const endpoint_t endpoints[] = {
    {"Auto profile: home", "home", 1},
    {"Sleep profile", "sleep", 2},
    {"Away", "away", 1},
    {"Night", "night", 2},
    {"Auto profile: away", "away", 3},
    {"Auto custom gamma", "gamma", 4},
    {"Auto custom offset", "offset", 5},
};

static const char *const day_labels[] = {"Standard", "Silent", "Sensitive", "Custom"};
static const char *const night_labels[] = {"Classic", "Quiet", "Balanced"};
static const char *const gamma_labels[AUTOCURVE_GAMMA_STEPS] = {
    "0.60", "0.70", "0.80", "0.90", "1.00", "1.15", "1.30", "1.50", "1.75", "2.00"};
static const char *const offset_labels[AUTOCURVE_OFFSET_STEPS] = {
    "-20", "-15", "-10", "-5", "0", "+5", "+10", "+15", "+20", "+25", "+30", "+35", "+40"};

static const endpoint_t *endpoint(uint16_t ep) {
  return ep >= AUTOCURVE_EP_FIRST && ep <= AUTOCURVE_EP_LAST ? &endpoints[ep - AUTOCURVE_EP_FIRST]
                                                             : NULL;
}

autocurve_selector_t autocurve_selector_at(uint16_t ep) {
  switch (ep) {
  case 6:
    return AUTOCURVE_SEL_HOME;
  case 7:
    return AUTOCURVE_SEL_NIGHT;
  case 10:
    return AUTOCURVE_SEL_AWAY;
  case 11:
    return AUTOCURVE_SEL_GAMMA;
  case 12:
    return AUTOCURVE_SEL_OFFSET;
  default:
    return AUTOCURVE_SEL_NONE;
  }
}

bool autocurve_switch_at(uint16_t ep, autocurve_context_t *which) {
  if (ep != 8 && ep != 9)
    return false;
  *which = ep == 8 ? AUTOCURVE_AWAY : AUTOCURVE_NIGHT;
  return true;
}

const char *autocurve_endpoint_name(uint16_t ep) {
  const endpoint_t *e = endpoint(ep);
  return e ? e->name : NULL;
}

uint8_t autocurve_tag_number(uint16_t ep) {
  const endpoint_t *e = endpoint(ep);
  return e ? e->number : 0;
}

const char *autocurve_tag_label(uint16_t ep) {
  const endpoint_t *e = endpoint(ep);
  return e ? e->tag : NULL;
}

uint8_t autocurve_selector_count(autocurve_selector_t sel) {
  switch (sel) {
  case AUTOCURVE_SEL_HOME:
  case AUTOCURVE_SEL_AWAY:
    return 4;
  case AUTOCURVE_SEL_NIGHT:
    return 3;
  case AUTOCURVE_SEL_GAMMA:
    return AUTOCURVE_GAMMA_STEPS;
  case AUTOCURVE_SEL_OFFSET:
    return AUTOCURVE_OFFSET_STEPS;
  default:
    return 0;
  }
}

const char *autocurve_mode_label(autocurve_selector_t sel, uint8_t mode) {
  if (mode >= autocurve_selector_count(sel))
    return NULL;
  switch (sel) {
  case AUTOCURVE_SEL_HOME:
  case AUTOCURVE_SEL_AWAY:
    return day_labels[mode];
  case AUTOCURVE_SEL_NIGHT:
    return night_labels[mode];
  case AUTOCURVE_SEL_GAMMA:
    return gamma_labels[mode];
  default:
    return offset_labels[mode];
  }
}

static uint8_t *field(autocurve_state_t *state, autocurve_selector_t sel) {
  switch (sel) {
  case AUTOCURVE_SEL_HOME:
    return &state->home;
  case AUTOCURVE_SEL_NIGHT:
    return &state->night;
  case AUTOCURVE_SEL_AWAY:
    return &state->away;
  case AUTOCURVE_SEL_GAMMA:
    return &state->gamma_index;
  default:
    return &state->offset_index;
  }
}

uint8_t autocurve_selector_value(const autocurve_state_t *state, autocurve_selector_t sel) {
  return sel < AUTOCURVE_SEL_NONE ? *field((autocurve_state_t *)state, sel) : 0;
}

bool autocurve_selector_apply(autocurve_state_t *state, autocurve_selector_t sel, uint8_t mode,
                              bool *changed) {
  *changed = false;
  if (mode >= autocurve_selector_count(sel))
    return false;
  uint8_t *value = field(state, sel);
  if (*value != mode) {
    *value = mode;
    *changed = true;
    autocurve_revise(state, false);
  }
  return true;
}

bool autocurve_switch_value(const autocurve_state_t *state, autocurve_context_t which) {
  return which == AUTOCURVE_AWAY ? state->f_away : state->f_night;
}

bool autocurve_switch_apply(autocurve_state_t *state, autocurve_context_t which, bool on,
                            uint64_t mark) {
  bool *value = which == AUTOCURVE_AWAY ? &state->f_away : &state->f_night;
  if (*value == on)
    return false;
  *value = on;
  *(which == AUTOCURVE_AWAY ? &state->t_away : &state->t_night) = mark;
  autocurve_revise(state, false);
  return true;
}

uint8_t autocurve_policy_value(const autocurve_state_t *state, autocurve_context_t which) {
  return which == AUTOCURVE_AWAY ? state->sou_away : state->sou_night;
}

bool autocurve_policy_apply(autocurve_state_t *state, autocurve_context_t which, uint8_t policy) {
  if (policy > 2 && policy != AUTOCURVE_POLICY_NULL)
    return false;
  *(which == AUTOCURVE_AWAY ? &state->sou_away : &state->sou_night) = policy;
  return true;
}

unsigned autocurve_boot_policies(autocurve_state_t *state, const char *skip_key,
                                 const char *running) {
  if (skip_key && skip_key[0] && running && !strcmp(skip_key, running))
    return 0;
  unsigned changed = autocurve_startup(state);
  if (changed)
    autocurve_revise(state, false);
  return changed;
}
