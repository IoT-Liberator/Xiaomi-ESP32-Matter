#pragma once
/* `FanMode = Auto` on EP1 in S3 (docs/AUTO_CURVE.md, "FanMode Auto"). Sleep is published as
 * FanMode Auto there, so the write keeps Sleep, turns another mode into Auto, or starts a purifier
 * that is off directly in the mode the contexts ask for, with one atomic SetModeIf(start = true).
 * Pure: the caller sends what this module decides. */
#include "autocurve_sync.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  AUTOCURVE_FAN_TODAY,      /* not S3: the behaviour of today */
  AUTOCURVE_FAN_BUSY,       /* another power or mode mutation is not read back yet: no effect */
  AUTOCURVE_FAN_KEEP_SLEEP, /* on and in Sleep: stays, an intent all the same */
  AUTOCURVE_FAN_SET_AUTO,   /* on in another mode: Auto, by the normal path */
  AUTOCURVE_FAN_START,      /* off: a start in the desired mode, sent once its set is confirmed */
} autocurve_fan_t;

typedef struct {
  void *ctx;
  /* SetModeIf(mode, expect_gen, require_set, require_rev, start = true). */
  bool (*set_mode_if)(void *ctx, uint8_t mode, uint16_t expect_gen, autocurve_set_t set,
                      uint16_t rev, uint32_t *seq);
} autocurve_start_port_t;

typedef struct {
  autocurve_start_port_t port;
  bool waiting;  /* admitted, waiting for its set */
  bool inflight; /* sent, until its result and read-back */
  bool acked;
  autocurve_set_t set;
  uint16_t gen;
  uint32_t seq;
} autocurve_start_t;

void autocurve_start_init(autocurve_start_t *start, const autocurve_start_port_t *port);
/* Admits a write of FanMode Auto from the host state, the contexts and the last CurveState.
 * `other_pending`: another power or mode mutation of the user is not yet read back. The caller
 * drops an unsent context switch for every result but TODAY and BUSY, and for SET_AUTO sends the
 * mode itself, even while a switch to Sleep is in flight. */
autocurve_fan_t autocurve_start_admit(autocurve_start_t *start, autocurve_host_t host, bool f_away,
                                      bool f_night, const autocurve_report_t *mcu,
                                      bool other_pending);
/* A new intent or a profile edit drops a start not yet sent. */
void autocurve_start_cancel(autocurve_start_t *start);
/* The session ended: a start still waiting for its set is abandoned. */
void autocurve_start_reset(autocurve_start_t *start);
/* Sends the start once `confirmed` (the set's confirmation in this session) holds. */
void autocurve_start_tick(autocurve_start_t *start, bool confirmed, uint16_t rev);
void autocurve_start_result(autocurve_start_t *start, uint32_t seq, autocurve_result_t result);
void autocurve_start_report(autocurve_start_t *start);
/* Admitted and not yet read back: later power or mode mutations get Busy. */
bool autocurve_start_busy(const autocurve_start_t *start);

#ifdef __cplusplus
}
#endif
