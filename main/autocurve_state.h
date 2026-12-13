#pragma once
/* The persistent state of the Auto and Sleep curve profiles (docs/AUTO_CURVE.md): the profiles,
 * the Away and Night switches with their time marks, the start-up policies, the four context
 * slots and the revision of each curve set. Pure: no NVS, no clock, no Matter. The caller stores
 * the encoded text in the namespace `autocurve` under `state_a` and `state_b`. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AUTOCURVE_VERSION 1u
/* The encoded record with its terminating NUL; it fits one NVS page entry span. */
#define AUTOCURVE_TEXT_MAX 112u
#define AUTOCURVE_SLOTS 4u
#define AUTOCURVE_GAMMA_STEPS 10u
#define AUTOCURVE_OFFSET_STEPS 13u
/* Seconds between the CHIP epoch (2000-01-01) and the Unix epoch. */
#define AUTOCURVE_CHIP_EPOCH_S 946684800ull
/* The time mark: never changed, changed without a known time, or UTC seconds from 2. */
#define AUTOCURVE_T_NEVER 0ull
#define AUTOCURVE_T_UNKNOWN 1ull
#define AUTOCURVE_POLICY_NULL 0xFFu

typedef enum { AUTOCURVE_SET_AUTO = 0, AUTOCURVE_SET_SLEEP = 1 } autocurve_set_t;
typedef enum {
  AUTOCURVE_DAY_STANDARD = 0,
  AUTOCURVE_DAY_SILENT = 1,
  AUTOCURVE_DAY_SENSITIVE = 2,
  AUTOCURVE_DAY_CUSTOM = 3,
} autocurve_day_t;
typedef enum {
  AUTOCURVE_NIGHT_CLASSIC = 0,
  AUTOCURVE_NIGHT_QUIET = 1,
  AUTOCURVE_NIGHT_BALANCED = 2,
} autocurve_night_t;
typedef enum { AUTOCURVE_AWAY = 0, AUTOCURVE_NIGHT = 1 } autocurve_context_t;

typedef struct {
  uint16_t gamma_x100;
  int8_t offset;
  uint8_t cap;
} autocurve_params_t;

/* The immutable snapshot behind a revision. rev 0: no revision allocated yet. */
typedef struct {
  uint16_t rev;
  autocurve_params_t params;
  uint8_t profile;
  bool f_away, f_night;
} autocurve_snapshot_t;

typedef struct {
  uint8_t home, away, night;         /* profile IDs */
  uint8_t gamma_index, offset_index; /* the Custom profile */
  bool f_away, f_night;
  uint64_t t_away, t_night;
  uint8_t sou_away, sou_night; /* StartUpOnOff: AUTOCURVE_POLICY_NULL, 0 off, 1 on, 2 toggle */
  uint32_t ctx[AUTOCURVE_SLOTS];
  autocurve_snapshot_t set[2];
} autocurve_state_t;

/* A stored record: the state and its generation. */
typedef struct {
  uint32_t gen;
  autocurve_state_t state;
} autocurve_record_t;

extern const uint16_t autocurve_gamma_table[AUTOCURVE_GAMMA_STEPS];

void autocurve_defaults(autocurve_state_t *state);
/* The parameters a profile stands for; the Custom profile takes the state's gamma and offset. */
autocurve_params_t autocurve_profile_params(const autocurve_state_t *state, autocurve_set_t set,
                                            uint8_t profile);
/* The snapshot the state asks for now, without its revision. */
autocurve_snapshot_t autocurve_wanted(const autocurve_state_t *state, autocurve_set_t set);
/* Gives each set whose snapshot differs from the one stored (or, with `assign`, that has none) a
 * new revision, 1..65535 and then 1 again. Returns whether anything changed. */
bool autocurve_revise(autocurve_state_t *state, bool assign);
/* Whether the fields are in their domains (profiles, indices, policies, slots, snapshots). */
bool autocurve_state_valid(const autocurve_state_t *state);

/* `text` receives a NUL-terminated record of at most AUTOCURVE_TEXT_MAX bytes. */
bool autocurve_encode(const autocurve_record_t *record, char *text, size_t size);
/* False for a wrong length, alphabet, version or CRC, or a field outside its domain. */
bool autocurve_decode(const char *text, autocurve_record_t *record);
/* Serial number order, so a wrapped generation is still the newer one. */
bool autocurve_newer(uint32_t a, uint32_t b);
/* Picks the newer valid record of the two. Returns 0 (a), 1 (b) or -1 when neither is valid. */
int autocurve_pick(bool a_valid, const autocurve_record_t *a, bool b_valid,
                   const autocurve_record_t *b);
/* The record a write replaces: the invalid one, else the older one. */
int autocurve_write_slot(bool a_valid, const autocurve_record_t *a, bool b_valid,
                         const autocurve_record_t *b);

/* A time mark from a moment: UTC seconds when known, else AUTOCURVE_T_UNKNOWN. */
uint64_t autocurve_mark(bool utc_known, uint64_t utc_s);
uint64_t autocurve_mark_from_chip(bool known, uint64_t chip_s);

/* Context rules (attributes 40-43). 0 is an empty slot. */
bool autocurve_rule_valid(uint32_t rule);
bool autocurve_rule_enabled(uint32_t rule);
/* The action of a rule on a switch: 0 none, 1 on, 2 off. */
uint8_t autocurve_rule_action(uint32_t rule, autocurve_context_t which);
/* The actions of the slots due at this local minute; for each switch the lowest slot wins.
 * weekday: Monday 0. */
void autocurve_rules_at(const uint32_t *slots, uint8_t weekday, uint16_t minute, uint8_t action[2]);

/* Local time to UTC for the recovery. Returns false for a minute that does not exist (skipped by
 * a clock change); for a repeated minute it gives the first occurrence. local_min: minutes since
 * the Unix epoch in local time. */
typedef bool (*autocurve_local_to_utc_t)(void *ctx, int64_t local_min, int64_t *utc_s);
/* The recovery at boot: for each switch, the last occurrence of the last 7 days up to `now_utc`
 * is applied when it is newer than the switch's time mark; it moves the mark even when the value
 * is already the one asked for. Returns a mask of the switches whose value changed (bit 0 Away,
 * bit 1 Night); `marked` receives a mask of the marks moved. */
unsigned autocurve_recover(autocurve_state_t *state, int64_t now_utc,
                           autocurve_local_to_utc_t to_utc, void *ctx, unsigned *marked);

/* The StartUpOnOff policies, once per boot unless skipped after an OTA. Returns a mask of the
 * switches changed; their time mark becomes AUTOCURVE_T_UNKNOWN. */
unsigned autocurve_startup(autocurve_state_t *state);

#ifdef __cplusplus
}
#endif
