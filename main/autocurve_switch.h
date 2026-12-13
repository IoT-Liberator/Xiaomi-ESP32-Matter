#pragma once
/* Auto <-> Sleep from the Away and Night contexts (docs/AUTO_CURVE.md, "Switching"). Pure: the
 * caller reports switch changes, user intents, the MCU's CurveState and the results of what was
 * sent; this module decides whether and when one SetModeIf(start = false) leaves. */
#include "autocurve_sync.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AUTOCURVE_DEBOUNCE_MS 300u

typedef struct {
  void *ctx;
  /* SetModeIf(mode, expect_gen, require_set, require_rev, start = false). False when nothing
   * could be queued. */
  bool (*set_mode_if)(void *ctx, uint8_t mode, uint16_t expect_gen, autocurve_set_t set,
                      uint16_t rev, uint32_t *seq);
} autocurve_switch_port_t;

typedef struct {
  autocurve_switch_port_t port;
  /* The change not yet served: the contexts and the MCU's generation before its first switch
   * change, and the time of its last one. */
  bool pending, before_away, before_night;
  uint16_t gen;
  uint32_t last_ms;
  /* The switch in flight: sent, then acked, then read back. */
  bool inflight, acked;
  uint32_t seq;
} autocurve_switch_t;

/* What the caller knows at the moment of a decision. */
typedef struct {
  autocurve_host_t host;
  bool f_away, f_night;   /* the contexts now */
  bool have_report;       /* a CurveState of this session */
  autocurve_report_t mcu; /* the last one */
  bool external_auto;     /* the external Auto is active */
  bool sets_confirmed;    /* both sets confirmed with their current revisions */
  autocurve_snapshot_t set[2];
} autocurve_switch_view_t;

void autocurve_switch_init(autocurve_switch_t *sw, const autocurve_switch_port_t *port);
/* A switch changed by a Matter command (scenes and OnWithTimedOff included) or the program. The
 * view holds the contexts before the change. Outside S3 the change only updates the state and
 * never switches, not even once S3 is reached. */
void autocurve_switch_changed(autocurve_switch_t *sw, const autocurve_switch_view_t *before,
                              uint32_t now);
/* A user intent (EP1, MIIO, external Auto, a program action), a profile edit or a recovery that
 * changed a switch: an unsent switch is dropped. One in flight is not withdrawn. */
void autocurve_switch_cancel(autocurve_switch_t *sw);
/* The session ended: nothing in flight any more, nothing pending. */
void autocurve_switch_reset(autocurve_switch_t *sw);
void autocurve_switch_result(autocurve_switch_t *sw, uint32_t seq, autocurve_result_t result);
/* A CurveState: completes the read-back of the switch in flight; an intent on the MCU since the
 * first unserved change (its generation moved) drops the pending one. */
void autocurve_switch_report(autocurve_switch_t *sw, const autocurve_report_t *report);
void autocurve_switch_tick(autocurve_switch_t *sw, const autocurve_switch_view_t *view,
                           uint32_t now);
/* A change pending or in flight (attribute 38). */
bool autocurve_switch_busy(const autocurve_switch_t *sw);
/* A mode change reported with last_mode_cause 1 came from a context: never manual. */
bool autocurve_switch_from_context(const autocurve_report_t *report);

#ifdef __cplusplus
}
#endif
