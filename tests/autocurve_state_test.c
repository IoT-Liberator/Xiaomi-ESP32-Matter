#include "autocurve_state.h"
#include "boot_health_core.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* 2026-12-03 00:00 UTC, a Thursday. The test zone is UTC+02 without daylight saving. */
#define DEC3 1796256000LL
#define HOUR 3600LL

typedef struct {
  int offset_min;
  int64_t skipped, repeated; /* local minutes, -1 for none */
} zone_t;

static bool to_utc(void *ctx, int64_t local_min, int64_t *utc_s) {
  const zone_t *zone = ctx;
  if (local_min == zone->skipped)
    return false;
  int64_t offset = zone->offset_min;
  if (local_min == zone->repeated)
    offset += 60; /* the first of the two: still on the earlier, larger offset */
  *utc_s = (local_min - offset) * 60;
  return true;
}

/* A rule every day of the week at a local minute. */
static uint32_t daily(unsigned hour, unsigned minute, unsigned night, unsigned away) {
  return 0xFF000000u | away << 17 | night << 15 | (hour * 60 + minute);
}

static bool same_state(const autocurve_state_t *a, const autocurve_state_t *b) {
  return a->home == b->home && a->away == b->away && a->night == b->night &&
         a->gamma_index == b->gamma_index && a->offset_index == b->offset_index &&
         a->f_away == b->f_away && a->f_night == b->f_night && a->t_away == b->t_away &&
         a->t_night == b->t_night && a->sou_away == b->sou_away && a->sou_night == b->sou_night &&
         !memcmp(a->ctx, b->ctx, sizeof(a->ctx)) && !memcmp(a->set, b->set, sizeof(a->set));
}

static void test_defaults_and_profiles(void) {
  autocurve_state_t s;
  autocurve_defaults(&s);
  assert(s.home == 0 && s.away == 2 && s.night == 1 && !s.f_away && !s.f_night);
  assert(s.t_away == 0 && s.t_night == 0 && s.set[0].rev == 0 && s.set[1].rev == 0);
  assert(s.sou_away == AUTOCURVE_POLICY_NULL && s.sou_night == AUTOCURVE_POLICY_NULL);
  assert(autocurve_state_valid(&s));
  autocurve_params_t p = autocurve_profile_params(&s, AUTOCURVE_SET_AUTO, AUTOCURVE_DAY_CUSTOM);
  assert(p.gamma_x100 == 100 && p.offset == 0 && p.cap == 5);
  s.gamma_index = 0;
  s.offset_index = 12;
  p = autocurve_profile_params(&s, AUTOCURVE_SET_AUTO, AUTOCURVE_DAY_CUSTOM);
  assert(p.gamma_x100 == 60 && p.offset == 40 && p.cap == 5);
  s.offset_index = 0;
  assert(autocurve_profile_params(&s, AUTOCURVE_SET_AUTO, 3).offset == -20);
  p = autocurve_profile_params(&s, AUTOCURVE_SET_SLEEP, AUTOCURVE_NIGHT_CLASSIC);
  assert(p.gamma_x100 == 100 && p.offset == 0 && p.cap == 0);
  /* The effective day set: the away profile while Away is on. */
  autocurve_defaults(&s);
  assert(autocurve_wanted(&s, AUTOCURVE_SET_AUTO).profile == 0);
  s.f_away = true;
  assert(autocurve_wanted(&s, AUTOCURVE_SET_AUTO).profile == 2);
  assert(autocurve_wanted(&s, AUTOCURVE_SET_AUTO).params.gamma_x100 == 60);
  assert(autocurve_wanted(&s, AUTOCURVE_SET_SLEEP).profile == 1);
  /* Domains. */
  s.home = 4;
  assert(!autocurve_state_valid(&s));
  autocurve_defaults(&s);
  s.night = 3;
  assert(!autocurve_state_valid(&s));
  autocurve_defaults(&s);
  s.gamma_index = 10;
  assert(!autocurve_state_valid(&s));
  autocurve_defaults(&s);
  s.offset_index = 13;
  assert(!autocurve_state_valid(&s));
  autocurve_defaults(&s);
  s.sou_night = 3;
  assert(!autocurve_state_valid(&s));
  autocurve_defaults(&s);
  s.ctx[2] = 0xFF018528u; /* Night 3 */
  assert(!autocurve_state_valid(&s));
}

static void test_revisions(void) {
  autocurve_state_t s;
  autocurve_defaults(&s);
  /* No revision until the first eligible session assigns one to both sets. */
  assert(!autocurve_revise(&s, false));
  assert(s.set[0].rev == 0 && s.set[1].rev == 0);
  s.home = 1;
  assert(!autocurve_revise(&s, false) && s.set[0].rev == 0);
  assert(autocurve_revise(&s, true));
  assert(s.set[0].rev == 1 && s.set[1].rev == 1);
  assert(s.set[0].params.gamma_x100 == 160 && s.set[0].profile == 1);
  assert(s.set[1].params.cap == 2 && s.set[1].params.offset == 15);
  /* Nothing new: no revision, assign or not. */
  assert(!autocurve_revise(&s, true) && s.set[0].rev == 1);
  /* A profile edit revises its set only. */
  s.night = 2;
  assert(autocurve_revise(&s, false) && s.set[0].rev == 1 && s.set[1].rev == 2);
  /* A switch revises both sets, even with the same parameters. */
  s.f_night = true;
  assert(autocurve_revise(&s, false) && s.set[0].rev == 2 && s.set[1].rev == 3);
  assert(s.set[0].f_night && s.set[1].f_night);
  /* A profile with the same parameters is still a new snapshot. */
  s.away = 0;
  s.f_away = true;
  assert(autocurve_revise(&s, false) && s.set[0].profile == 0 && s.set[0].rev == 3);
  s.away = 1;
  assert(autocurve_revise(&s, false) && s.set[0].rev == 4);
  /* The Custom profile follows its gamma and offset. */
  s.away = 3;
  assert(autocurve_revise(&s, false) && s.set[0].params.gamma_x100 == 100);
  s.gamma_index = 9;
  assert(autocurve_revise(&s, false) && s.set[0].params.gamma_x100 == 200);
  /* Wrap: 65535, then 1, never 0. */
  s.set[0].rev = 0xFFFFu;
  s.offset_index = 5;
  assert(autocurve_revise(&s, false) && s.set[0].rev == 1);
}

static void test_record(void) {
  autocurve_record_t r = {.gen = 7};
  autocurve_defaults(&r.state);
  r.state.home = 3;
  r.state.away = 1;
  r.state.night = 2;
  r.state.gamma_index = 9;
  r.state.offset_index = 12;
  r.state.f_away = true;
  r.state.f_night = true;
  r.state.t_away = 0xFFFFFFFFull + 2;
  r.state.t_night = AUTOCURVE_T_UNKNOWN;
  r.state.sou_away = 2;
  r.state.sou_night = 0;
  r.state.ctx[0] = 0xFF008528u;
  r.state.ctx[1] = 0xFF0101A4u;
  r.state.ctx[3] = 0x7F008528u;
  autocurve_revise(&r.state, true);
  uint8_t raw[AUTOCURVE_RECORD_BYTES];
  assert(autocurve_encode(&r, raw, sizeof(raw)));
  assert(sizeof(raw) == 65 && raw[0] == 1 && raw[1] == 7 && raw[2] == 0);
  autocurve_record_t back;
  assert(autocurve_decode(raw, sizeof(raw), &back));
  assert(back.gen == 7 && same_state(&back.state, &r.state));
  assert(!autocurve_encode(&r, raw, sizeof(raw) - 1));
  autocurve_record_t bad = r;
  bad.state.home = 9;
  assert(!autocurve_encode(&bad, raw, sizeof(raw)));
  assert(!autocurve_decode(raw, sizeof(raw) - 1, &back));
  assert(!autocurve_decode(raw, sizeof(raw) + 1, &back));
  assert(!autocurve_decode(NULL, 0, &back));

  /* A single flipped bit anywhere in the record disqualifies it. */
  for (size_t i = 0; i < sizeof(raw); ++i) {
    raw[i] ^= 1;
    assert(!autocurve_decode(raw, sizeof(raw), &back));
    raw[i] ^= 1;
  }
  /* A valid CRC cannot legitimize a different version or invalid fields. */
  const uint8_t offsets[] = {0, 5, 10, 52};
  for (size_t i = 0; i < sizeof(offsets); ++i) {
    assert(autocurve_encode(&r, raw, sizeof(raw)));
    raw[offsets[i]] = 0xFF;
    uint32_t crc = boot_health_crc32(raw, sizeof(raw) - 4);
    for (unsigned j = 0; j < 4; ++j)
      raw[sizeof(raw) - 4 + j] = (uint8_t)(crc >> (8 * j));
    assert(!autocurve_decode(raw, sizeof(raw), &back));
    assert(back.gen == 7 && same_state(&back.state, &r.state));
  }
}

static void test_pick(void) {
  autocurve_record_t a = {.gen = 0xFFFFFFFFu}, b = {.gen = 1};
  autocurve_defaults(&a.state);
  autocurve_defaults(&b.state);
  /* Wrap: 1 comes after 0xFFFFFFFF. */
  assert(autocurve_newer(1, 0xFFFFFFFFu) && !autocurve_newer(0xFFFFFFFFu, 1));
  assert(!autocurve_newer(5, 5));
  assert(autocurve_pick(true, &a, true, &b) == 1);
  assert(autocurve_write_slot(true, &a, true, &b) == 0);
  b.gen = 0xFFFFFFFEu;
  assert(autocurve_pick(true, &a, true, &b) == 0);
  assert(autocurve_write_slot(true, &a, true, &b) == 1);
  /* A corrupt record: the other; none: defaults (the caller), and the write goes to a. */
  assert(autocurve_pick(false, &a, true, &b) == 1);
  assert(autocurve_write_slot(false, &a, true, &b) == 0);
  assert(autocurve_pick(true, &a, false, &b) == 0);
  assert(autocurve_write_slot(true, &a, false, &b) == 1);
  assert(autocurve_pick(false, &a, false, &b) == -1);
  assert(autocurve_write_slot(false, &a, false, &b) == 0);
}

static void test_marks(void) {
  assert(autocurve_mark(false, 1234) == AUTOCURVE_T_UNKNOWN);
  assert(autocurve_mark(true, 0) == 2 && autocurve_mark(true, 1) == 2);
  assert(autocurve_mark(true, DEC3) == (uint64_t)DEC3);
  assert(autocurve_mark_from_chip(true, 0) == AUTOCURVE_CHIP_EPOCH_S);
  assert(autocurve_mark_from_chip(false, 5) == AUTOCURVE_T_UNKNOWN);
  /* Past 32 bits: no alias with "never" or "unknown", through the record as well. */
  const uint64_t big[] = {0xFFFFFFFFull, 0x100000000ull, 0x100000001ull};
  for (unsigned i = 0; i < 3; ++i) {
    autocurve_record_t r = {.gen = 3};
    autocurve_defaults(&r.state);
    r.state.t_night = autocurve_mark(true, big[i]);
    assert(r.state.t_night == big[i]);
    uint8_t raw[AUTOCURVE_RECORD_BYTES];
    autocurve_record_t back;
    assert(autocurve_encode(&r, raw, sizeof(raw)) && autocurve_decode(raw, sizeof(raw), &back));
    assert(back.state.t_night == big[i]);
  }
}

static void test_rules(void) {
  /* The examples of the specification. */
  assert(autocurve_rule_valid(0));
  assert(autocurve_rule_valid(0xFF008528u) && autocurve_rule_enabled(0xFF008528u));
  assert(daily(22, 0, 1, 0) == 0xFF008528u && daily(7, 0, 2, 0) == 0xFF0101A4u);
  assert(autocurve_rule_action(0xFF008528u, AUTOCURVE_NIGHT) == 1);
  assert(autocurve_rule_action(0xFF008528u, AUTOCURVE_AWAY) == 0);
  assert(autocurve_rule_action(0xFF0101A4u, AUTOCURVE_NIGHT) == 2);
  assert(!autocurve_rule_valid(0xFF0085A0u)); /* minute 1440 */
  assert(!autocurve_rule_valid(0x80008000u)); /* no day */
  /* Disabled: kept and read back, never due. */
  assert(autocurve_rule_valid(0x7F008528u) && !autocurve_rule_enabled(0x7F008528u));
  assert(autocurve_rule_action(0x7F008528u, AUTOCURVE_NIGHT) == 0);
  /* Reading a disabled entry must preserve each action, unlike executing it. */
  autocurve_rule_t disabled = autocurve_rule_unpack(0x7F048528u);
  assert(!disabled.enabled && disabled.days == 127 && disabled.minute == 1320);
  assert(disabled.away == 2 && disabled.night == 1);
  uint32_t packed;
  assert(autocurve_rule_pack(&disabled, &packed) && packed == 0x7F048528u);
  assert(!autocurve_rule_action(packed, AUTOCURVE_AWAY));
  assert(!autocurve_rule_action(packed, AUTOCURVE_NIGHT));
  disabled.enabled = true;
  assert(autocurve_rule_pack(&disabled, &packed) && packed == 0xFF048528u);
  assert(autocurve_rule_action(packed, AUTOCURVE_AWAY) == 2);
  assert(autocurve_rule_action(packed, AUTOCURVE_NIGHT) == 1);
  /* A field of 3, the reserved bits, no switch. */
  assert(!autocurve_rule_valid(0xFF018528u));
  assert(!autocurve_rule_valid(daily(22, 0, 0, 3)));
  for (unsigned bit = 11; bit <= 14; ++bit)
    assert(!autocurve_rule_valid(0xFF008528u | 1u << bit));
  for (unsigned bit = 19; bit <= 23; ++bit)
    assert(!autocurve_rule_valid(0xFF008528u | 1u << bit));
  assert(!autocurve_rule_valid(daily(22, 0, 0, 0)));
  assert(autocurve_rule_valid(daily(22, 0, 0, 1)) && autocurve_rule_valid(daily(23, 59, 2, 2)));
  /* The same minute: for each switch the lowest slot. */
  uint32_t slots[4] = {daily(22, 0, 1, 0), daily(22, 0, 2, 1), daily(22, 0, 0, 2), 0};
  uint8_t action[2];
  autocurve_rules_at(slots, 3, 22 * 60, action);
  assert(action[AUTOCURVE_AWAY] == 1 && action[AUTOCURVE_NIGHT] == 1);
  autocurve_rules_at(slots, 3, 22 * 60 + 1, action);
  assert(action[0] == 0 && action[1] == 0);
  slots[0] = 0x01008528u | 1u << 31; /* Monday only */
  autocurve_rules_at(slots, 1, 22 * 60, action);
  assert(action[AUTOCURVE_NIGHT] == 2 && action[AUTOCURVE_AWAY] == 1);
  autocurve_rules_at(slots, 0, 22 * 60, action);
  assert(action[AUTOCURVE_NIGHT] == 1);
}

static void test_recovery(void) {
  zone_t zone = {120, -1, -1};
  const int64_t local_dec3 = DEC3 / 60; /* local midnight of 3 December, in local minutes */
  autocurve_state_t s;
  unsigned marked;

  /* An occurrence at 09:00 local and a command at 09:30: the occurrence is older, suppressed. */
  autocurve_defaults(&s);
  s.ctx[0] = daily(9, 0, 1, 0);
  s.t_night = autocurve_mark(true, DEC3 + 7 * HOUR + 1800); /* 09:30 local */
  assert(autocurve_recover(&s, DEC3 + 10 * HOUR, to_utc, &zone, &marked) == 0);
  assert(marked == 0 && !s.f_night);
  /* An occurrence after the command: applied. */
  s.ctx[0] = daily(10, 0, 1, 0);
  assert(autocurve_recover(&s, DEC3 + 9 * HOUR, to_utc, &zone, &marked) == 2);
  assert(marked == 2 && s.f_night && s.t_night == (uint64_t)(DEC3 + 8 * HOUR));
  /* Again: nothing newer than the mark. */
  assert(autocurve_recover(&s, DEC3 + 9 * HOUR, to_utc, &zone, &marked) == 0 && marked == 0);

  /* Never changed: any occurrence of the last 7 days is newer. */
  autocurve_defaults(&s);
  s.ctx[1] = daily(22, 0, 0, 1);
  assert(autocurve_recover(&s, DEC3 + 6 * HOUR, to_utc, &zone, &marked) == 1);
  assert(s.f_away && s.t_away == (uint64_t)(DEC3 - 4 * HOUR)); /* yesterday 22:00 local */
  /* Changed without a time: no occurrence is newer. */
  autocurve_defaults(&s);
  s.ctx[1] = daily(22, 0, 0, 1);
  s.t_away = AUTOCURVE_T_UNKNOWN;
  assert(autocurve_recover(&s, DEC3 + 6 * HOUR, to_utc, &zone, &marked) == 0 && marked == 0);
  assert(!s.f_away && s.t_away == AUTOCURVE_T_UNKNOWN);

  /* Night off at 06:00, Night on at 07:00 and off at 08:00 missed, recovery at 09:00: Night stays
   * off and its mark moves to 08:00, so the 07:00 occurrence can never apply later. */
  autocurve_defaults(&s);
  s.ctx[0] = daily(7, 0, 1, 0);
  s.ctx[1] = daily(8, 0, 2, 0);
  s.t_night = autocurve_mark(true, DEC3 + 4 * HOUR); /* 06:00 local, the command */
  assert(autocurve_recover(&s, DEC3 + 7 * HOUR, to_utc, &zone, &marked) == 0);
  assert(marked == 2 && !s.f_night && s.t_night == (uint64_t)(DEC3 + 6 * HOUR));
  /* The 08:00 slot is cleared and the unit restarts: still off. */
  s.ctx[1] = 0;
  assert(autocurve_recover(&s, DEC3 + 7 * HOUR + 60, to_utc, &zone, &marked) == 0);
  assert(!s.f_night && marked == 0);

  /* The last 7 days: a weekly slot is found a week minus a minute later, and not at exactly a
   * week, where the window (now - 7 days, now] has only the new occurrence, here skipped. */
  autocurve_defaults(&s);
  s.ctx[0] = (1u << 31) | (1u << (24 + 3)) | (1u << 15) | (12 * 60); /* Thursdays 12:00 */
  zone.skipped = local_dec3 + 7 * 1440 + 12 * 60;
  assert(autocurve_recover(&s, DEC3 + 7 * 86400 + 10 * HOUR, to_utc, &zone, &marked) == 0);
  assert(marked == 0);
  assert(autocurve_recover(&s, DEC3 + 7 * 86400 + 10 * HOUR - 60, to_utc, &zone, &marked) == 2);
  assert(s.t_night == (uint64_t)(DEC3 + 10 * HOUR));
  zone.skipped = -1;
  /* Disabled slots produce nothing. */
  autocurve_defaults(&s);
  s.ctx[0] = 0x7F008528u;
  assert(autocurve_recover(&s, DEC3 + 23 * HOUR, to_utc, &zone, &marked) == 0 && marked == 0);
  /* The same minute: the lowest slot wins. */
  autocurve_defaults(&s);
  s.ctx[0] = daily(5, 0, 2, 0);
  s.ctx[1] = daily(5, 0, 1, 0);
  s.f_night = true;
  assert(autocurve_recover(&s, DEC3 + 5 * HOUR, to_utc, &zone, &marked) == 2 && !s.f_night);

  /* A skipped minute has no occurrence; a repeated one counts once, at its first instance. */
  autocurve_defaults(&s);
  s.ctx[0] = daily(3, 0, 1, 0);
  zone.skipped = local_dec3 + 3 * 60;
  assert(autocurve_recover(&s, DEC3 + 4 * HOUR, to_utc, &zone, &marked) == 2);
  assert(s.t_night == (uint64_t)(DEC3 - 86400 + 1 * HOUR)); /* the day before */
  autocurve_defaults(&s);
  s.ctx[0] = daily(3, 0, 1, 0);
  zone.skipped = -1;
  zone.repeated = local_dec3 + 3 * 60;
  assert(autocurve_recover(&s, DEC3 + 4 * HOUR, to_utc, &zone, &marked) == 2);
  assert(s.t_night == (uint64_t)(DEC3 + 0 * HOUR));
}

static void test_startup(void) {
  autocurve_state_t s;
  autocurve_defaults(&s);
  s.t_away = s.t_night = 99;
  assert(autocurve_startup(&s) == 0 && s.t_away == 99); /* null: nothing */
  s.sou_away = 1;
  s.sou_night = 0;
  assert(autocurve_startup(&s) == 1 && s.f_away && s.t_away == AUTOCURVE_T_UNKNOWN);
  assert(!s.f_night && s.t_night == 99); /* already off: unchanged */
  s.sou_away = 2;
  s.sou_night = 2;
  assert(autocurve_startup(&s) == 3 && !s.f_away && s.f_night);
  assert(s.t_night == AUTOCURVE_T_UNKNOWN);
}

int main(void) {
  test_defaults_and_profiles();
  test_revisions();
  test_record();
  test_pick();
  test_marks();
  test_rules();
  test_recovery();
  test_startup();
  puts("autocurve_state_test: ok");
  return 0;
}
