#include "autocurve_switch.h"
#include <string.h>

void autocurve_switch_init(autocurve_switch_t *sw, const autocurve_switch_port_t *port) {
  memset(sw, 0, sizeof(*sw));
  sw->port = *port;
}

void autocurve_switch_changed(autocurve_switch_t *sw, const autocurve_switch_view_t *before,
                              uint32_t now) {
  if (before->host != AUTOCURVE_S3 || !before->have_report) {
    sw->pending = false; /* saved, never switched */
    return;
  }
  if (!sw->pending) {
    sw->pending = true;
    sw->before_away = before->f_away;
    sw->before_night = before->f_night;
    sw->gen = before->mcu.mode_gen;
  }
  sw->last_ms = now;
}

void autocurve_switch_cancel(autocurve_switch_t *sw) { sw->pending = false; }

void autocurve_switch_reset(autocurve_switch_t *sw) {
  sw->pending = sw->inflight = sw->acked = false;
}

void autocurve_switch_result(autocurve_switch_t *sw, uint32_t seq, autocurve_result_t result) {
  if (!sw->inflight || seq != sw->seq)
    return;
  if (result == AUTOCURVE_ACK)
    sw->acked = true;
  else
    sw->inflight = false; /* Stale or unknown: nothing more, never sent again */
}

void autocurve_switch_report(autocurve_switch_t *sw, const autocurve_report_t *report) {
  if (sw->inflight && sw->acked)
    sw->inflight = sw->acked = false; /* read back */
  if (sw->pending && report->mode_gen != sw->gen)
    sw->pending = false; /* an intent reached the MCU: it wins */
}

void autocurve_switch_tick(autocurve_switch_t *sw, const autocurve_switch_view_t *view,
                           uint32_t now) {
  if (!sw->pending || sw->inflight || now - sw->last_ms < AUTOCURVE_DEBOUNCE_MS)
    return;
  autocurve_set_t want = autocurve_desired_set(view->f_away, view->f_night);
  const autocurve_report_t *mcu = &view->mcu;
  /* Each of these ends the change with nothing sent. */
  if (view->host != AUTOCURVE_S3 || !view->have_report ||
      want == autocurve_desired_set(sw->before_away, sw->before_night) || !mcu->power ||
      (mcu->mode != AUTOCURVE_MODE_AUTO && mcu->mode != AUTOCURVE_MODE_SLEEP) ||
      view->external_auto) {
    sw->pending = false;
    return;
  }
  if (!view->sets_confirmed)
    return; /* waits; later changes merge into it */
  uint8_t mode = want == AUTOCURVE_SET_SLEEP ? AUTOCURVE_MODE_SLEEP : AUTOCURVE_MODE_AUTO;
  sw->pending = false;
  if (mcu->mode == mode)
    return;
  uint32_t seq;
  if (sw->port.set_mode_if(sw->port.ctx, mode, sw->gen, want, view->set[want].rev, &seq)) {
    sw->inflight = true;
    sw->acked = false;
    sw->seq = seq;
  }
}

bool autocurve_switch_busy(const autocurve_switch_t *sw) { return sw->pending || sw->inflight; }

bool autocurve_switch_from_context(const autocurve_report_t *report) {
  return report->last_mode_cause == 1;
}
