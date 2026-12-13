#pragma once
/* Loading the two curve sets onto the MCU over service 91 of MIIO and the host states that follow
 * from the link (docs/AUTO_CURVE.md, "Loading the sets"). Pure: the caller hands in the link, the
 * MCU's CurveState reports and the results of what was sent, and gives this module a port to send
 * through. No link types, no clock, no Matter. */
#include "autocurve_state.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AUTOCURVE_FIRST_STATE_MS 2000u /* the first CurveState, then GetCurveState */
#define AUTOCURVE_FIRST_STATE_TRIES 3u
#define AUTOCURVE_CONFIRM_MS 500u   /* CurveState after a SetCurve ack */
#define AUTOCURVE_SILENCE_MS 25000u /* an eligible session without CurveState is reset */
#define AUTOCURVE_BUSY_RETRY_MS 200u
#define AUTOCURVE_BUSY_TRIES 5u
#define AUTOCURVE_APPLIED_NULL 0xFFFFu
#define AUTOCURVE_DESIRED_NONE 0xFFu

typedef enum {
  AUTOCURVE_LINK_NONE,       /* the MCU not yet probed since its start */
  AUTOCURVE_LINK_MIIO,       /* plain MIIO: the MCU answered the probe with an error */
  AUTOCURVE_LINK_INELIGIBLE, /* armed, without the curve capability (91:2 bit 2) */
  AUTOCURVE_LINK_ELIGIBLE,
} autocurve_link_t;

typedef enum {
  AUTOCURVE_H0,
  AUTOCURVE_H1,
  AUTOCURVE_H2,
  AUTOCURVE_H3, /* eligible, before the first CurveState */
  AUTOCURVE_S2, /* eligible, the MCU's curve is inactive */
  AUTOCURVE_S3, /* eligible, the MCU runs the curve */
} autocurve_host_t;

/* The MCU's modes as MIIO 2:5 numbers them. */
#define AUTOCURVE_MODE_AUTO 0u
#define AUTOCURVE_MODE_SLEEP 1u

typedef struct {
  uint16_t rev;
  autocurve_params_t params;
} autocurve_set_report_t;

/* Telemetry::CurveState. */
typedef struct {
  bool power;
  uint8_t mode;
  uint16_t mode_gen;
  uint8_t last_mode_cause;
  bool curve_active;
  autocurve_set_report_t set[2];
  bool avg_valid;
  uint16_t avg_x10;
  uint16_t curve_target, ramp_cmd;
} autocurve_report_t;

typedef enum {
  AUTOCURVE_ACK,
  AUTOCURVE_NACK_OUT_OF_RANGE,
  AUTOCURVE_NACK_UNSUPPORTED,
  AUTOCURVE_NACK_BUSY,
  AUTOCURVE_NACK_STALE, /* SetModeIf: an intent came first */
  /* A timeout after the transport's retries, another NACK, an overflowing queue: unknown whether
   * the MCU applied it. */
  AUTOCURVE_UNCERTAIN,
} autocurve_result_t;

typedef struct {
  void *ctx;
  /* Each returns false when nothing could be queued; `seq` names the frame for its result. */
  bool (*set_curve)(void *ctx, autocurve_set_t set, uint16_t rev, autocurve_params_t params,
                    uint32_t *seq);
  bool (*get_state)(void *ctx, uint32_t *seq);
  /* The link's existing recovery: reset the session. */
  void (*reset_link)(void *ctx);
  /* Writes the persistent state; false when it could not (no space, degraded store). */
  bool (*commit)(void *ctx);
} autocurve_port_t;

typedef struct {
  bool want, inflight, acked, confirmed;
  uint16_t sent_rev;
  uint32_t seq;
  uint32_t acked_ms, retry_at;
  uint8_t busy, error; /* error: 0 none, 1 OutOfRange, 2 Unsupported */
  bool probed;         /* GetCurveState sent for this ack */
} autocurve_sync_set_t;

typedef struct {
  autocurve_port_t port;
  autocurve_state_t *state; /* the persistent state, owned by the caller */
  autocurve_link_t link;
  bool group_started;
  /* Per session. */
  bool initialised, have_report, no_state, uncertain, get_inflight;
  autocurve_report_t report;
  uint32_t report_ms, session_ms, first_deadline, get_seq;
  uint8_t first_tries;
  autocurve_sync_set_t set[2];
} autocurve_sync_t;

void autocurve_sync_init(autocurve_sync_t *sync, autocurve_state_t *state,
                         const autocurve_port_t *port);
/* The Matter group EP6-EP12 has started. Before that nothing is sent and no revision written. */
void autocurve_sync_group_started(autocurve_sync_t *sync);
/* A new session or the loss of one; anything in flight is forgotten. */
void autocurve_sync_link(autocurve_sync_t *sync, autocurve_link_t link, uint32_t now);
void autocurve_sync_report(autocurve_sync_t *sync, const autocurve_report_t *report, uint32_t now);
void autocurve_sync_result(autocurve_sync_t *sync, uint32_t seq, autocurve_result_t result,
                           uint32_t now);
/* The persistent state changed (a profile, a switch): sets with a new revision are sent again. */
void autocurve_sync_edit(autocurve_sync_t *sync);
void autocurve_sync_tick(autocurve_sync_t *sync, uint32_t now);

autocurve_host_t autocurve_sync_host(const autocurve_sync_t *sync);
/* Both sets confirmed with the current revisions in this session. */
bool autocurve_sync_confirmed(const autocurve_sync_t *sync, autocurve_set_t set);

/* The EP1 vendor attributes 36-39. `durable_fault`: the store is degraded or the published state
 * is not durable. `switching`: a context switch is in progress (autocurve_switch.h). */
typedef struct {
  uint8_t desired;  /* 36, AUTOCURVE_DESIRED_NONE in H1 and H2 */
  uint16_t applied; /* 37, AUTOCURVE_APPLIED_NULL for null */
  bool pending;     /* 38 */
  uint8_t error;    /* 39 */
} autocurve_attrs_t;
autocurve_attrs_t autocurve_sync_attrs(const autocurve_sync_t *sync, uint32_t now,
                                       bool durable_fault, bool switching);
/* The set `dorit` would use: Auto when Away is on or Night is off, else Sleep. */
autocurve_set_t autocurve_desired_set(bool f_away, bool f_night);

#ifdef __cplusplus
}
#endif
