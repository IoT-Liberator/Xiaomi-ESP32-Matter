#include "autocurve_link.h"

#include "miot_uart_ext.h"

#include <stdio.h>
#include <string.h>

static struct {
  autocurve_state_t *state;
  autocurve_link_commit_t commit;
  autocurve_sync_t sync;
  autocurve_switch_t sw;
  autocurve_start_t start;
  autocurve_link_t link;
  uint32_t generation;
  uint32_t next_tag, read_tag, read_ms;
  bool external, reset;
} at;

static uint32_t tag(void) {
  at.next_tag = (at.next_tag + 1u) & MIOT_EXT_USER_MASK;
  if (!at.next_tag)
    at.next_tag = 1;
  return at.next_tag;
}

static bool submit(miot_operation_t op, uint16_t piid, const char *value, uint32_t *seq) {
  miot_property_t p;
  uint32_t t = tag();
  memset(&p, 0, sizeof p);
  p.siid = MIOT_EXT_SIID;
  p.piid = piid;
  if (value)
    snprintf(p.value, sizeof p.value, "\"%s\"", value);
  if (!miot_uart_ext_request(op, &p, 1, t))
    return false;
  *seq = t;
  return true;
}

static bool set_curve(void *ctx, autocurve_set_t set, uint16_t rev, autocurve_params_t params,
                      uint32_t *seq) {
  char value[48];
  (void)ctx;
  snprintf(value, sizeof value, "%u,%u,%u,%d,%u", set == AUTOCURVE_SET_SLEEP ? 1u : 0u,
           (unsigned)rev, (unsigned)params.gamma_x100, (int)params.offset, (unsigned)params.cap);
  return submit(MIOT_SET, 31, value, seq);
}

static bool get_state(void *ctx, uint32_t *seq) {
  (void)ctx;
  return submit(MIOT_GET, 30, NULL, seq);
}

static void reset_link(void *ctx) {
  (void)ctx;
  at.reset = true;
}

static bool commit(void *ctx) {
  (void)ctx;
  return at.commit && at.commit();
}

static bool mode_if(bool start, uint8_t mode, uint16_t expect_gen, autocurve_set_t set,
                    uint16_t rev, uint32_t *seq) {
  char value[48];
  snprintf(value, sizeof value, "%u,%u,%u,%u,%u", (unsigned)mode, (unsigned)expect_gen,
           set == AUTOCURVE_SET_SLEEP ? 1u : 0u, (unsigned)rev, start ? 1u : 0u);
  return submit(MIOT_SET, 32, value, seq);
}

static bool set_mode_if(void *ctx, uint8_t mode, uint16_t expect_gen, autocurve_set_t set,
                        uint16_t rev, uint32_t *seq) {
  (void)ctx;
  return mode_if(false, mode, expect_gen, set, rev, seq);
}

static bool start_mode_if(void *ctx, uint8_t mode, uint16_t expect_gen, autocurve_set_t set,
                          uint16_t rev, uint32_t *seq) {
  (void)ctx;
  return mode_if(true, mode, expect_gen, set, rev, seq);
}

void autocurve_link_init(autocurve_state_t *state, autocurve_link_commit_t commit_fn) {
  autocurve_port_t port = {NULL, set_curve, get_state, reset_link, commit};
  autocurve_switch_port_t sw_port = {NULL, set_mode_if};
  autocurve_start_port_t start_port = {NULL, start_mode_if};
  memset(&at, 0, sizeof at);
  at.state = state;
  at.commit = commit_fn;
  autocurve_sync_init(&at.sync, state, &port);
  autocurve_switch_init(&at.sw, &sw_port);
  autocurve_start_init(&at.start, &start_port);
}

void autocurve_link_group_started(void) {
  if (at.state)
    autocurve_sync_group_started(&at.sync);
}

static void view(autocurve_switch_view_t *out, bool away, bool night) {
  memset(out, 0, sizeof *out);
  out->host = autocurve_sync_host(&at.sync);
  out->f_away = away;
  out->f_night = night;
  out->have_report = at.sync.have_report;
  out->mcu = at.sync.report;
  out->external_auto = at.external;
  out->sets_confirmed = autocurve_sync_confirmed(&at.sync, AUTOCURVE_SET_AUTO) &&
                        autocurve_sync_confirmed(&at.sync, AUTOCURVE_SET_SLEEP);
  out->set[0] = at.state->set[0];
  out->set[1] = at.state->set[1];
}

/* The MCU's code for a request of service 91 (docs/MIIO_EXTENSIONS.md section 3). */
static autocurve_result_t result_of(const miot_ext_result_t *result) {
  if (result->outcome == MIOT_DONE && result->code == 0)
    return AUTOCURVE_ACK;
  if (result->outcome != MIOT_REJECTED)
    return AUTOCURVE_UNCERTAIN;
  switch (result->code) {
  case MIOT_EXT_OUT_OF_RANGE:
    return AUTOCURVE_NACK_OUT_OF_RANGE;
  case MIOT_EXT_UNSUPPORTED:
    return AUTOCURVE_NACK_UNSUPPORTED;
  case MIOT_EXT_BUSY:
    return AUTOCURVE_NACK_BUSY;
  case MIOT_EXT_STALE:
    return AUTOCURVE_NACK_STALE;
  default:
    return AUTOCURVE_UNCERTAIN;
  }
}

static autocurve_link_t link_now(uint32_t *generation) {
  miot_ext_info_t info;
  switch (miot_uart_ext_state(generation)) {
  case MIOT_EXT_ABSENT:
    return AUTOCURVE_LINK_MIIO;
  case MIOT_EXT_ARMED:
    miot_uart_ext_info(&info);
    if (!info.read)
      return AUTOCURVE_LINK_NONE; /* its capabilities are being read */
    return (info.caps & MIOT_EXT_CAP_CURVES) ? AUTOCURVE_LINK_ELIGIBLE : AUTOCURVE_LINK_INELIGIBLE;
  default:
    return AUTOCURVE_LINK_NONE;
  }
}

void autocurve_link_poll(uint32_t now) {
  uint32_t generation;
  autocurve_link_t link;
  autocurve_report_t report;
  miot_ext_result_t result;
  if (!at.state)
    return;
  link = link_now(&generation);
  if (link != at.link || generation != at.generation) {
    /* A new arming, or none: what was in flight is forgotten on both sides. */
    at.link = link;
    at.generation = generation;
    at.read_tag = 0;
    at.read_ms = now;
    while (miot_uart_ext_take_result(&result)) {
    }
    (void)miot_uart_ext_take_curve(&report);
    autocurve_sync_link(&at.sync, link, now);
    autocurve_switch_reset(&at.sw);
    autocurve_start_reset(&at.start);
  }
  /* The results first, then the state they led to: the order of an acknowledgement and the
   * report that follows it. */
  while (miot_uart_ext_take_result(&result)) {
    autocurve_result_t r;
    if (result.tag == at.read_tag) {
      at.read_tag = 0; /* the periodic read: its value came as the curve state */
      continue;
    }
    r = result_of(&result);
    if (result.outcome == MIOT_CANCELLED)
      continue; /* the link was reset: the change of arming forgets it */
    autocurve_sync_result(&at.sync, result.tag, r, now);
    autocurve_switch_result(&at.sw, result.tag, r);
    autocurve_start_result(&at.start, result.tag, r);
  }
  if (link == AUTOCURVE_LINK_ELIGIBLE && miot_uart_ext_take_curve(&report)) {
    autocurve_sync_report(&at.sync, &report, now);
    autocurve_switch_report(&at.sw, &report);
    autocurve_start_report(&at.start);
  }
  if (link == AUTOCURVE_LINK_ELIGIBLE && !at.read_tag &&
      now - at.read_ms >= AUTOCURVE_LINK_READ_MS) {
    uint32_t seq;
    if (submit(MIOT_GET, 30, NULL, &seq)) {
      at.read_tag = seq;
      at.read_ms = now;
    }
  }
  autocurve_sync_tick(&at.sync, now);
  autocurve_start_tick(&at.start, autocurve_sync_confirmed(&at.sync, at.start.set),
                       at.state->set[at.start.set].rev);
  {
    autocurve_switch_view_t v;
    view(&v, at.state->f_away, at.state->f_night);
    autocurve_switch_tick(&at.sw, &v, now);
  }
}

void autocurve_link_external(bool active) { at.external = active; }

void autocurve_link_edit(void) {
  if (!at.state)
    return;
  autocurve_sync_edit(&at.sync);
  autocurve_switch_cancel(&at.sw);
  autocurve_start_cancel(&at.start);
}

void autocurve_link_switch_changed(bool away_before, bool night_before, uint32_t now) {
  autocurve_switch_view_t before;
  if (!at.state)
    return;
  autocurve_sync_edit(&at.sync);
  view(&before, away_before, night_before);
  autocurve_switch_changed(&at.sw, &before, now);
}

void autocurve_link_intent(void) {
  if (!at.state)
    return;
  autocurve_switch_cancel(&at.sw);
  autocurve_start_cancel(&at.start);
}

autocurve_fan_t autocurve_link_fan_auto(bool other_pending) {
  autocurve_fan_t fan;
  if (!at.state)
    return AUTOCURVE_FAN_TODAY;
  if (autocurve_sync_host(&at.sync) == AUTOCURVE_S3 && !at.sync.have_report)
    return AUTOCURVE_FAN_BUSY;
  fan = autocurve_start_admit(&at.start, autocurve_sync_host(&at.sync), at.state->f_away,
                              at.state->f_night, &at.sync.report, other_pending);
  if (fan != AUTOCURVE_FAN_TODAY && fan != AUTOCURVE_FAN_BUSY)
    autocurve_switch_cancel(&at.sw);
  return fan;
}

int autocurve_link_program(bool on, uint8_t mode) {
  autocurve_host_t host = at.state ? autocurve_sync_host(&at.sync) : AUTOCURVE_H0;
  char value[32];
  uint32_t seq;
  if ((host != AUTOCURVE_S2 && host != AUTOCURVE_S3) || at.link != AUTOCURVE_LINK_ELIGIBLE ||
      !at.sync.have_report)
    return -1;
  if (on)
    snprintf(value, sizeof value, "%u,1,%u", (unsigned)at.sync.report.mode_gen, (unsigned)mode);
  else
    snprintf(value, sizeof value, "%u,0,-", (unsigned)at.sync.report.mode_gen);
  if (!submit(MIOT_SET, 33, value, &seq))
    return 0;
  /* Its result is nobody's: Stale means the panel won, anything else ends the occurrence. */
  autocurve_switch_cancel(&at.sw);
  autocurve_start_cancel(&at.start);
  return 1;
}

bool autocurve_link_pm_average(uint32_t now, uint16_t *avg_x10) {
  if (!at.state || at.link != AUTOCURVE_LINK_ELIGIBLE || !at.sync.have_report ||
      !at.sync.report.avg_valid || now - at.sync.report_ms > AUTOCURVE_SILENCE_MS)
    return false;
  *avg_x10 = at.sync.report.avg_x10;
  return true;
}

bool autocurve_link_start_busy(void) { return at.state && autocurve_start_busy(&at.start); }

bool autocurve_link_sleep_is_auto(void) {
  return at.state && autocurve_sync_host(&at.sync) == AUTOCURVE_S3;
}

bool autocurve_link_context_mode(uint8_t mode) {
  if (!at.state)
    return false;
  return autocurve_switch_busy(&at.sw) || (at.sync.have_report && at.sync.report.mode == mode &&
                                           autocurve_switch_from_context(&at.sync.report));
}

bool autocurve_link_take_reset(void) {
  bool reset = at.reset;
  at.reset = false;
  return reset;
}

autocurve_host_t autocurve_link_host(void) { return autocurve_sync_host(&at.sync); }

autocurve_attrs_t autocurve_link_attrs(uint32_t now, bool durable_fault) {
  autocurve_attrs_t none = {AUTOCURVE_DESIRED_NONE, AUTOCURVE_APPLIED_NULL, false, 0};
  if (!at.state)
    return none;
  return autocurve_sync_attrs(&at.sync, now, durable_fault, autocurve_switch_busy(&at.sw));
}
