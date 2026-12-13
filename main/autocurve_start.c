#include "autocurve_start.h"
#include <string.h>

void autocurve_start_init(autocurve_start_t *start, const autocurve_start_port_t *port) {
  memset(start, 0, sizeof(*start));
  start->port = *port;
}

autocurve_fan_t autocurve_start_admit(autocurve_start_t *start, autocurve_host_t host, bool f_away,
                                      bool f_night, const autocurve_report_t *mcu,
                                      bool other_pending) {
  if (host != AUTOCURVE_S3)
    return AUTOCURVE_FAN_TODAY;
  if (other_pending || autocurve_start_busy(start))
    return AUTOCURVE_FAN_BUSY;
  if (mcu->power)
    return mcu->mode == AUTOCURVE_MODE_SLEEP ? AUTOCURVE_FAN_KEEP_SLEEP : AUTOCURVE_FAN_SET_AUTO;
  start->waiting = true;
  start->set = autocurve_desired_set(f_away, f_night);
  start->gen = mcu->mode_gen; /* the generation seen at admission */
  return AUTOCURVE_FAN_START;
}

void autocurve_start_cancel(autocurve_start_t *start) { start->waiting = false; }

void autocurve_start_reset(autocurve_start_t *start) {
  start->waiting = start->inflight = start->acked = false;
}

void autocurve_start_tick(autocurve_start_t *start, bool confirmed, uint16_t rev) {
  if (!start->waiting || !confirmed)
    return;
  start->waiting = false;
  uint8_t mode = start->set == AUTOCURVE_SET_SLEEP ? AUTOCURVE_MODE_SLEEP : AUTOCURVE_MODE_AUTO;
  uint32_t seq;
  if (start->port.set_mode_if(start->port.ctx, mode, start->gen, start->set, rev, &seq)) {
    start->inflight = true;
    start->acked = false;
    start->seq = seq;
  }
}

void autocurve_start_result(autocurve_start_t *start, uint32_t seq, autocurve_result_t result) {
  if (!start->inflight || seq != start->seq)
    return;
  if (result == AUTOCURVE_ACK)
    start->acked = true;
  else /* Stale: the panel won and the purifier stays off. Unknown: no retry either. */
    start->inflight = false;
}

void autocurve_start_report(autocurve_start_t *start) {
  if (start->inflight && start->acked)
    start->inflight = start->acked = false;
}

bool autocurve_start_busy(const autocurve_start_t *start) {
  return start->waiting || start->inflight;
}
