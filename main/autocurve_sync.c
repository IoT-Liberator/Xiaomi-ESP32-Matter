#include "autocurve_sync.h"
#include <string.h>

static bool elapsed(uint32_t now, uint32_t since, uint32_t ms) { return now - since >= ms; }
static bool reached(uint32_t now, uint32_t at) { return (int32_t)(now - at) >= 0; }

static bool same_params(autocurve_params_t a, autocurve_params_t b) {
  return a.gamma_x100 == b.gamma_x100 && a.offset == b.offset && a.cap == b.cap;
}

void autocurve_sync_init(autocurve_sync_t *sync, autocurve_state_t *state,
                         const autocurve_port_t *port) {
  memset(sync, 0, sizeof(*sync));
  sync->state = state;
  sync->port = *port;
}

static void forget_session(autocurve_sync_t *sync, uint32_t now) {
  sync->initialised = sync->have_report = sync->no_state = false;
  sync->uncertain = sync->get_inflight = false;
  memset(sync->set, 0, sizeof(sync->set));
  memset(&sync->report, 0, sizeof(sync->report));
  sync->session_ms = sync->report_ms = now;
  sync->first_deadline = now + AUTOCURVE_FIRST_STATE_MS;
  sync->first_tries = 0;
}

void autocurve_sync_link(autocurve_sync_t *sync, autocurve_link_t link, uint32_t now) {
  sync->link = link;
  forget_session(sync, now);
}

/* Once per eligible session, after the first CurveState and the group's start: revisions for a
 * fresh state, written before anything is sent, then both sets. */
static void initialise(autocurve_sync_t *sync) {
  if (sync->initialised || !sync->group_started || !sync->have_report ||
      sync->link != AUTOCURVE_LINK_ELIGIBLE)
    return;
  autocurve_state_t before = *sync->state;
  if (autocurve_revise(sync->state, true) && !sync->port.commit(sync->port.ctx)) {
    *sync->state = before; /* not durable: nothing is sent with a revision that may be lost */
    return;
  }
  sync->initialised = true;
  for (unsigned i = 0; i < 2; ++i)
    sync->set[i].want = true;
}

void autocurve_sync_group_started(autocurve_sync_t *sync) {
  sync->group_started = true;
  initialise(sync);
}

static bool matches_current(const autocurve_sync_t *sync, unsigned i,
                            const autocurve_set_report_t *got) {
  const autocurve_snapshot_t *snap = &sync->state->set[i];
  return snap->rev != 0 && got->rev == snap->rev && same_params(got->params, snap->params);
}

void autocurve_sync_report(autocurve_sync_t *sync, const autocurve_report_t *report, uint32_t now) {
  if (sync->link != AUTOCURVE_LINK_ELIGIBLE)
    return;
  sync->report = *report;
  sync->have_report = true;
  sync->report_ms = now;
  sync->no_state = false;
  sync->get_inflight = false;
  initialise(sync);
  for (unsigned i = 0; i < 2; ++i) {
    autocurve_sync_set_t *set = &sync->set[i];
    const autocurve_set_report_t *got = &report->set[i];
    bool current = matches_current(sync, i, got);
    if (sync->uncertain) {
      /* Reconcile from the snapshot: what the MCU holds is confirmed or sent again. */
      set->confirmed = current;
      set->want = sync->initialised && !current;
      set->inflight = set->acked = false;
      set->busy = 0;
      if (current)
        set->error = 0;
      continue;
    }
    if (set->acked && !set->confirmed && got->rev == set->sent_rev && current) {
      set->confirmed = true;
      set->error = 0;
    }
    if (set->error == 2 && report->curve_active && !set->inflight)
      set->want = true; /* Unsupported: sent again once the MCU runs the curve */
  }
  sync->uncertain = false;
}

static void become_uncertain(autocurve_sync_t *sync) {
  sync->uncertain = true;
  for (unsigned i = 0; i < 2; ++i) {
    sync->set[i].inflight = false;
    sync->set[i].confirmed = false;
  }
}

void autocurve_sync_result(autocurve_sync_t *sync, uint32_t seq, autocurve_result_t result,
                           uint32_t now) {
  if (sync->link != AUTOCURVE_LINK_ELIGIBLE)
    return;
  if (sync->get_inflight && seq == sync->get_seq) {
    if (result != AUTOCURVE_ACK)
      sync->get_inflight = false; /* asked again at the next tick */
    return;
  }
  for (unsigned i = 0; i < 2; ++i) {
    autocurve_sync_set_t *set = &sync->set[i];
    if (!set->inflight || seq != set->seq)
      continue; /* a late answer to a withdrawn or earlier send */
    set->inflight = false;
    switch (result) {
    case AUTOCURVE_ACK:
      set->acked = true;
      set->acked_ms = now;
      set->busy = 0;
      break;
    case AUTOCURVE_NACK_OUT_OF_RANGE:
      set->error = 1;
      break;
    case AUTOCURVE_NACK_UNSUPPORTED:
      set->error = 2;
      break;
    case AUTOCURVE_NACK_BUSY:
      if (++set->busy < AUTOCURVE_BUSY_TRIES) {
        set->want = true;
        set->retry_at = now + AUTOCURVE_BUSY_RETRY_MS;
      } else {
        become_uncertain(sync);
      }
      break;
    default:
      become_uncertain(sync);
      break;
    }
    return;
  }
}

void autocurve_sync_edit(autocurve_sync_t *sync) {
  if (!sync->initialised)
    return;
  for (unsigned i = 0; i < 2; ++i) {
    autocurve_sync_set_t *set = &sync->set[i];
    if (sync->state->set[i].rev != set->sent_rev || (!set->confirmed && !set->acked)) {
      set->want = true; /* replaces an unsent one; one in flight finishes first */
      set->confirmed = false;
      set->busy = 0;
    }
  }
}

static void ask_state(autocurve_sync_t *sync) {
  uint32_t seq;
  if (sync->get_inflight)
    return;
  if (sync->port.get_state(sync->port.ctx, &seq)) {
    sync->get_inflight = true;
    sync->get_seq = seq;
  }
}

void autocurve_sync_tick(autocurve_sync_t *sync, uint32_t now) {
  if (sync->link != AUTOCURVE_LINK_ELIGIBLE)
    return;
  if (elapsed(now, sync->report_ms, AUTOCURVE_SILENCE_MS)) {
    sync->port.reset_link(sync->port.ctx);
    forget_session(sync, now);
    return;
  }
  if (!sync->have_report) {
    if (reached(now, sync->first_deadline)) {
      if (sync->first_tries < AUTOCURVE_FIRST_STATE_TRIES) {
        sync->get_inflight = false;
        ask_state(sync);
        ++sync->first_tries;
        sync->first_deadline = now + AUTOCURVE_FIRST_STATE_MS;
      } else {
        sync->no_state = true;
      }
    }
    return;
  }
  if (sync->uncertain) {
    ask_state(sync); /* nothing else of the curve before the snapshot */
    return;
  }
  for (unsigned i = 0; i < 2; ++i) {
    autocurve_sync_set_t *set = &sync->set[i];
    if (set->acked && !set->confirmed && !set->probed &&
        elapsed(now, set->acked_ms, AUTOCURVE_CONFIRM_MS)) {
      set->probed = true;
      ask_state(sync);
    }
  }
  if (!sync->initialised)
    return;
  for (unsigned i = 0; i < 2; ++i) {
    autocurve_sync_set_t *set = &sync->set[i];
    const autocurve_snapshot_t *snap = &sync->state->set[i];
    if (!set->want || set->inflight || !reached(now, set->retry_at) || snap->rev == 0)
      continue;
    uint32_t seq;
    if (!sync->port.set_curve(sync->port.ctx, (autocurve_set_t)i, snap->rev, snap->params, &seq)) {
      become_uncertain(sync);
      return;
    }
    set->want = set->acked = set->confirmed = set->probed = false;
    set->inflight = true;
    set->seq = seq;
    set->sent_rev = snap->rev;
  }
}

autocurve_host_t autocurve_sync_host(const autocurve_sync_t *sync) {
  switch (sync->link) {
  case AUTOCURVE_LINK_NONE:
    return AUTOCURVE_H0;
  case AUTOCURVE_LINK_MIIO:
    return AUTOCURVE_H1;
  case AUTOCURVE_LINK_INELIGIBLE:
    return AUTOCURVE_H2;
  default:
    if (!sync->have_report)
      return AUTOCURVE_H3;
    return sync->report.curve_active ? AUTOCURVE_S3 : AUTOCURVE_S2;
  }
}

bool autocurve_sync_confirmed(const autocurve_sync_t *sync, autocurve_set_t set) {
  return sync->link == AUTOCURVE_LINK_ELIGIBLE && sync->set[set].confirmed &&
         sync->set[set].sent_rev == sync->state->set[set].rev && !sync->set[set].want &&
         matches_current(sync, set, &sync->report.set[set]);
}

/* Use the MCU's curve set and its confirmed snapshot, even during a context change. */
static autocurve_assignment_t active_profile(autocurve_set_t used,
                                             const autocurve_snapshot_t *snap) {
  return (autocurve_assignment_t){autocurve_scenario(used, snap->f_away), snap->profile};
}

autocurve_attrs_t autocurve_sync_attrs(const autocurve_sync_t *sync, uint32_t now,
                                       bool durable_fault, bool switching) {
  autocurve_attrs_t out = AUTOCURVE_NO_FEEDBACK;
  const autocurve_state_t *s = sync->state;
  autocurve_host_t host = autocurve_sync_host(sync);
  if (host >= AUTOCURVE_H3) {
    out.pending = sync->uncertain || switching;
    for (unsigned i = 0; i < 2; ++i)
      out.pending |= !autocurve_sync_confirmed(sync, (autocurve_set_t)i);
  }
  /* The set in use, confirmed in this session, while the curve is the MCU's active row. */
  const autocurve_report_t *r = &sync->report;
  if (host == AUTOCURVE_S3 && !elapsed(now, sync->report_ms, AUTOCURVE_SILENCE_MS) && r->power &&
      (r->mode == AUTOCURVE_MODE_AUTO || r->mode == AUTOCURVE_MODE_SLEEP) && r->ramp_cmd != 0) {
    autocurve_set_t used =
        r->mode == AUTOCURVE_MODE_SLEEP ? AUTOCURVE_SET_SLEEP : AUTOCURVE_SET_AUTO;
    const autocurve_snapshot_t *snap = &s->set[used];
    if (autocurve_sync_confirmed(sync, used) && r->set[used].rev == snap->rev)
      out.applied = active_profile(used, snap);
  }
  // ApplicationState is independent of the preference and outstanding writes to the other set.
  if (host == AUTOCURVE_H1 || host == AUTOCURVE_H2)
    out.application = 1; // Unsupported
  else if (out.applied.scenario != AUTOCURVE_NO_SCENARIO)
    out.application = 4; // Active
  else if (host >= AUTOCURVE_S2 && !elapsed(now, sync->report_ms, AUTOCURVE_SILENCE_MS)) {
    if (!r->power || host == AUTOCURVE_S2)
      out.application = 2; // Inactive
    else if (r->mode != AUTOCURVE_MODE_AUTO && r->mode != AUTOCURVE_MODE_SLEEP)
      out.application = 5; // Overridden: outside Auto/Sleep, regardless of how the mode changed
    else
      out.application = r->ramp_cmd ? 3 : 2; // Unconfirmed or inactive
  }
  /* In order: durability, no CurveState, the desired set's error, the other's. */
  if (durable_fault)
    out.error = 4;
  else if (host >= AUTOCURVE_H3 && sync->no_state)
    out.error = 3;
  else if (host == AUTOCURVE_S2 || host == AUTOCURVE_S3) {
    autocurve_set_t want = autocurve_desired_set(s->f_away, s->f_night);
    out.error = sync->set[want].error ? sync->set[want].error : sync->set[!want].error;
  }
  return out;
}
