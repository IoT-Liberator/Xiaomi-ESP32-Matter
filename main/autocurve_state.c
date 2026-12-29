#include "autocurve_state.h"
#include "boot_health_core.h"
#include <string.h>

#define DAY_MIN 1440
#define WEEK_S (7 * 86400)

const uint16_t autocurve_gamma_table[AUTOCURVE_GAMMA_STEPS] = {60,  70,  80,  90,  100,
                                                               115, 130, 150, 175, 200};

/* Day profiles: Standard, Silent, Sensitive (Custom comes from the state). Night: Classic, Quiet,
 * Balanced. The values marked provisional in the specification are tuned on the bench. */
static const autocurve_params_t day_params[3] = {{100, 0, 5}, {160, 0, 5}, {60, 0, 5}};
static const autocurve_params_t night_params[3] = {{100, 0, 0}, {200, 15, 2}, {150, 0, 3}};

autocurve_set_t autocurve_desired_set(bool f_away, bool f_night) {
  return f_night && !f_away ? AUTOCURVE_SET_SLEEP : AUTOCURVE_SET_AUTO;
}

uint8_t autocurve_scenario(autocurve_set_t set, bool away) {
  if (set == AUTOCURVE_SET_SLEEP)
    return AUTOCURVE_SCENARIO_SLEEP;
  return away ? AUTOCURVE_SCENARIO_AWAY : AUTOCURVE_SCENARIO_HOME;
}

void autocurve_defaults(autocurve_state_t *state) {
  memset(state, 0, sizeof(*state));
  state->home = AUTOCURVE_DAY_STANDARD;
  state->away = AUTOCURVE_DAY_SENSITIVE;
  state->night = AUTOCURVE_NIGHT_QUIET;
  state->gamma_index = 4;  /* 1.00 */
  state->offset_index = 4; /* 0 */
  state->sou_away = AUTOCURVE_POLICY_NULL;
  state->sou_night = AUTOCURVE_POLICY_NULL;
}

autocurve_params_t autocurve_profile_params(const autocurve_state_t *state, autocurve_set_t set,
                                            uint8_t profile) {
  if (set == AUTOCURVE_SET_SLEEP)
    return night_params[profile < 3 ? profile : 0];
  if (profile == AUTOCURVE_DAY_CUSTOM) {
    autocurve_params_t custom = {
        autocurve_gamma_table[state->gamma_index < AUTOCURVE_GAMMA_STEPS ? state->gamma_index : 4],
        (int8_t)(-20 +
                 5 * (state->offset_index < AUTOCURVE_OFFSET_STEPS ? state->offset_index : 4)),
        5};
    return custom;
  }
  return day_params[profile < 3 ? profile : 0];
}

autocurve_snapshot_t autocurve_wanted(const autocurve_state_t *state, autocurve_set_t set) {
  autocurve_snapshot_t snap = {0};
  snap.profile = set == AUTOCURVE_SET_SLEEP ? state->night
                 : state->f_away            ? state->away
                                            : state->home;
  snap.params = autocurve_profile_params(state, set, snap.profile);
  snap.f_away = state->f_away;
  snap.f_night = state->f_night;
  return snap;
}

static bool same_snapshot(const autocurve_snapshot_t *a, const autocurve_snapshot_t *b) {
  return a->params.gamma_x100 == b->params.gamma_x100 && a->params.offset == b->params.offset &&
         a->params.cap == b->params.cap && a->profile == b->profile && a->f_away == b->f_away &&
         a->f_night == b->f_night;
}

bool autocurve_revise(autocurve_state_t *state, bool assign) {
  bool changed = false;
  for (unsigned i = 0; i < 2; ++i) {
    autocurve_snapshot_t *stored = &state->set[i];
    autocurve_snapshot_t wanted = autocurve_wanted(state, (autocurve_set_t)i);
    if (stored->rev == 0 ? !assign : same_snapshot(stored, &wanted))
      continue;
    wanted.rev = stored->rev == 0xFFFFu ? 1 : (uint16_t)(stored->rev + 1);
    *stored = wanted;
    changed = true;
  }
  return changed;
}

/* The persistent layout places Night below Away. TLV and the scheduler use named fields. */
enum {
  RULE_NIGHT_SHIFT = 15,
  RULE_AWAY_SHIFT = 17,
  RULE_DAYS_SHIFT = 24,
  RULE_ENABLED_SHIFT = 31,
  RULE_UNUSED_BITS = 0x00f87800u
};

static bool rule_fields_valid(const autocurve_rule_t *r) {
  return r->days && r->days <= 127 && r->minute < DAY_MIN && r->away <= 2 && r->night <= 2 &&
         (r->away || r->night);
}

bool autocurve_rule_pack(const autocurve_rule_t *r, uint32_t *packed) {
  if (!rule_fields_valid(r))
    return false;
  *packed = ((uint32_t)r->enabled << RULE_ENABLED_SHIFT) | ((uint32_t)r->days << RULE_DAYS_SHIFT) |
            ((uint32_t)r->away << RULE_AWAY_SHIFT) | ((uint32_t)r->night << RULE_NIGHT_SHIFT) |
            r->minute;
  return true;
}

autocurve_rule_t autocurve_rule_unpack(uint32_t packed) {
  return (autocurve_rule_t){.enabled = packed >> RULE_ENABLED_SHIFT,
                            .days = (packed >> RULE_DAYS_SHIFT) & 127,
                            .minute = packed & 0x7ffu,
                            .away = (packed >> RULE_AWAY_SHIFT) & 3,
                            .night = (packed >> RULE_NIGHT_SHIFT) & 3};
}

static bool decode_rule(uint32_t packed, autocurve_rule_t *fields) {
  *fields = autocurve_rule_unpack(packed);
  return !(packed & RULE_UNUSED_BITS) && rule_fields_valid(fields);
}

bool autocurve_rule_valid(uint32_t rule) {
  autocurve_rule_t fields;
  return rule == 0 || decode_rule(rule, &fields);
}

static bool snapshot_valid(const autocurve_snapshot_t *snap, autocurve_set_t set) {
  if (snap->rev == 0) /* no revision yet: nothing else is stored */
    return !snap->params.gamma_x100 && !snap->params.offset && !snap->params.cap &&
           !snap->profile && !snap->f_away && !snap->f_night;
  return snap->params.gamma_x100 >= 60 && snap->params.gamma_x100 <= 200 &&
         snap->params.offset >= -20 && snap->params.offset <= 40 && snap->params.cap <= 5 &&
         snap->profile < (set == AUTOCURVE_SET_AUTO ? 4 : 3);
}

static bool policy_valid(uint8_t policy) { return policy == AUTOCURVE_POLICY_NULL || policy <= 2; }

bool autocurve_state_valid(const autocurve_state_t *state) {
  if (state->home > 3 || state->away > 3 || state->night > 2 ||
      state->gamma_index >= AUTOCURVE_GAMMA_STEPS ||
      state->offset_index >= AUTOCURVE_OFFSET_STEPS || !policy_valid(state->sou_away) ||
      !policy_valid(state->sou_night))
    return false;
  for (unsigned i = 0; i < AUTOCURVE_SLOTS; ++i)
    if (!autocurve_rule_valid(state->ctx[i]))
      return false;
  return snapshot_valid(&state->set[0], AUTOCURVE_SET_AUTO) &&
         snapshot_valid(&state->set[1], AUTOCURVE_SET_SLEEP);
}

static uint8_t *put16(uint8_t *p, uint16_t v) {
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
  return p + 2;
}
static uint8_t *put32(uint8_t *p, uint32_t v) {
  put16(p, (uint16_t)v);
  return put16(p + 2, (uint16_t)(v >> 16));
}
static uint8_t *put64(uint8_t *p, uint64_t v) {
  put32(p, (uint32_t)v);
  return put32(p + 4, (uint32_t)(v >> 32));
}
static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t get32(const uint8_t *p) { return get16(p) | (uint32_t)get16(p + 2) << 16; }
static uint64_t get64(const uint8_t *p) { return get32(p) | (uint64_t)get32(p + 4) << 32; }

bool autocurve_encode(const autocurve_record_t *record, uint8_t *raw, size_t capacity) {
  if (capacity < AUTOCURVE_RECORD_BYTES || !autocurve_state_valid(&record->state))
    return false;
  const autocurve_state_t *s = &record->state;
  uint8_t *p = raw;
  *p++ = AUTOCURVE_VERSION;
  p = put32(p, record->gen);
  *p++ = s->home;
  *p++ = s->away;
  *p++ = s->night;
  *p++ = s->gamma_index;
  *p++ = s->offset_index;
  *p++ = (uint8_t)(s->f_away | s->f_night << 1);
  p = put64(p, s->t_away);
  p = put64(p, s->t_night);
  *p++ = s->sou_away;
  *p++ = s->sou_night;
  for (unsigned i = 0; i < AUTOCURVE_SLOTS; ++i)
    p = put32(p, s->ctx[i]);
  for (unsigned i = 0; i < 2; ++i) {
    const autocurve_snapshot_t *snap = &s->set[i];
    p = put16(p, snap->rev);
    p = put16(p, snap->params.gamma_x100);
    *p++ = (uint8_t)snap->params.offset;
    *p++ = snap->params.cap;
    *p++ = snap->profile;
    *p++ = (uint8_t)(snap->f_away | snap->f_night << 1);
  }
  put32(p, boot_health_crc32(raw, AUTOCURVE_RECORD_BYTES - 4));
  return true;
}

bool autocurve_decode(const uint8_t *raw, size_t size, autocurve_record_t *record) {
  if (!raw || size != AUTOCURVE_RECORD_BYTES || raw[0] != AUTOCURVE_VERSION ||
      get32(raw + AUTOCURVE_RECORD_BYTES - 4) != boot_health_crc32(raw, AUTOCURVE_RECORD_BYTES - 4))
    return false;
  autocurve_record_t out;
  memset(&out, 0, sizeof(out));
  autocurve_state_t *s = &out.state;
  const uint8_t *p = raw + 1;
  out.gen = get32(p);
  p += 4;
  s->home = *p++;
  s->away = *p++;
  s->night = *p++;
  s->gamma_index = *p++;
  s->offset_index = *p++;
  uint8_t flags = *p++;
  if (flags & ~3u)
    return false;
  s->f_away = flags & 1;
  s->f_night = flags >> 1;
  s->t_away = get64(p);
  s->t_night = get64(p + 8);
  p += 16;
  s->sou_away = *p++;
  s->sou_night = *p++;
  for (unsigned i = 0; i < AUTOCURVE_SLOTS; ++i, p += 4)
    s->ctx[i] = get32(p);
  for (unsigned i = 0; i < 2; ++i) {
    autocurve_snapshot_t *snap = &s->set[i];
    snap->rev = get16(p);
    snap->params.gamma_x100 = get16(p + 2);
    snap->params.offset = (int8_t)p[4];
    snap->params.cap = p[5];
    snap->profile = p[6];
    if (p[7] & ~3u)
      return false;
    snap->f_away = p[7] & 1;
    snap->f_night = p[7] >> 1;
    p += 8;
  }
  if (!autocurve_state_valid(s))
    return false;
  *record = out;
  return true;
}

bool autocurve_newer(uint32_t a, uint32_t b) { return (int32_t)(a - b) > 0; }

int autocurve_pick(bool a_valid, const autocurve_record_t *a, bool b_valid,
                   const autocurve_record_t *b) {
  if (a_valid && b_valid)
    return autocurve_newer(b->gen, a->gen) ? 1 : 0;
  return a_valid ? 0 : b_valid ? 1 : -1;
}

int autocurve_write_slot(bool a_valid, const autocurve_record_t *a, bool b_valid,
                         const autocurve_record_t *b) {
  int current = autocurve_pick(a_valid, a, b_valid, b);
  return current == 0 ? 1 : 0;
}

uint64_t autocurve_mark(bool utc_known, uint64_t utc_s) {
  if (!utc_known)
    return AUTOCURVE_T_UNKNOWN;
  return utc_s < 2 ? 2 : utc_s;
}

uint64_t autocurve_mark_from_chip(bool known, uint64_t chip_s) {
  return autocurve_mark(known, chip_s + AUTOCURVE_CHIP_EPOCH_S);
}

static bool active_rule(uint32_t packed, autocurve_rule_t *r) {
  return decode_rule(packed, r) && r->enabled;
}

bool autocurve_rule_enabled(uint32_t rule) {
  autocurve_rule_t fields;
  return active_rule(rule, &fields);
}

static uint8_t rule_action(const autocurve_rule_t *r, autocurve_context_t which) {
  return which == AUTOCURVE_NIGHT ? r->night : r->away;
}

uint8_t autocurve_rule_action(uint32_t rule, autocurve_context_t which) {
  autocurve_rule_t fields;
  return active_rule(rule, &fields) ? rule_action(&fields, which) : 0;
}

static bool scheduled(uint32_t packed, uint8_t weekday, autocurve_rule_t *r) {
  return active_rule(packed, r) && weekday < 7 && (r->days & (1u << weekday));
}

void autocurve_rules_at(const uint32_t *slots, uint8_t weekday, uint16_t minute,
                        uint8_t action[2]) {
  action[0] = action[1] = 0;
  for (unsigned i = 0; i < AUTOCURVE_SLOTS; ++i) {
    autocurve_rule_t rule;
    if (!scheduled(slots[i], weekday, &rule) || rule.minute != minute)
      continue;
    for (unsigned w = 0; w < 2; ++w)
      if (!action[w])
        action[w] = rule_action(&rule, (autocurve_context_t)w);
  }
}

static int64_t floor_div(int64_t a, int64_t b) {
  return a / b - (a % b != 0 && (a < 0) != (b < 0));
}

unsigned autocurve_recover(autocurve_state_t *state, int64_t now_utc,
                           autocurve_local_to_utc_t to_utc, void *ctx, unsigned *marked) {
  int64_t best[2] = {-1, -1};
  uint8_t best_action[2] = {0, 0};
  /* Local days around the window: a zone is at most 14 h from UTC, one more day for margin. */
  int64_t first = floor_div(now_utc / 60 - 8 * DAY_MIN - 15 * 60, DAY_MIN);
  int64_t last = floor_div(now_utc / 60 + 15 * 60, DAY_MIN);
  for (int64_t day = first; day <= last; ++day) {
    uint8_t weekday = (uint8_t)((day % 7 + 7 + 3) % 7); /* 1970-01-01 was a Thursday */
    for (unsigned i = 0; i < AUTOCURVE_SLOTS; ++i) {
      autocurve_rule_t rule;
      if (!scheduled(state->ctx[i], weekday, &rule))
        continue;
      int64_t utc;
      if (!to_utc(ctx, day * DAY_MIN + rule.minute, &utc))
        continue; /* a skipped minute has no occurrence */
      if (utc > now_utc || utc <= now_utc - WEEK_S)
        continue;
      for (unsigned w = 0; w < 2; ++w) {
        uint8_t action = rule_action(&rule, (autocurve_context_t)w);
        /* Later wins; in the same minute the lowest slot, met first, stays. */
        if (action && utc > best[w]) {
          best[w] = utc;
          best_action[w] = action;
        }
      }
    }
  }
  unsigned changed = 0, moved = 0;
  for (unsigned w = 0; w < 2; ++w) {
    uint64_t *mark = w == AUTOCURVE_AWAY ? &state->t_away : &state->t_night;
    bool *value = w == AUTOCURVE_AWAY ? &state->f_away : &state->f_night;
    if (best[w] < 0 || *mark == AUTOCURVE_T_UNKNOWN)
      continue;
    uint64_t at = autocurve_mark(true, (uint64_t)best[w]);
    if (*mark != AUTOCURVE_T_NEVER && at <= *mark)
      continue;
    *mark = at;
    moved |= 1u << w;
    bool want = best_action[w] == 1;
    if (*value != want) {
      *value = want;
      changed |= 1u << w;
    }
  }
  if (marked)
    *marked = moved;
  return changed;
}

unsigned autocurve_startup(autocurve_state_t *state) {
  unsigned changed = 0;
  for (unsigned w = 0; w < 2; ++w) {
    uint8_t policy = w == AUTOCURVE_AWAY ? state->sou_away : state->sou_night;
    bool *value = w == AUTOCURVE_AWAY ? &state->f_away : &state->f_night;
    if (policy == AUTOCURVE_POLICY_NULL)
      continue;
    bool want = policy == 2 ? !*value : policy == 1;
    if (want == *value)
      continue;
    *value = want;
    *(w == AUTOCURVE_AWAY ? &state->t_away : &state->t_night) = AUTOCURVE_T_UNKNOWN;
    changed |= 1u << w;
  }
  return changed;
}
