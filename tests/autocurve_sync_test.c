#include "autocurve_sync.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* A port that records what is sent. */
typedef struct {
  unsigned set_curves, get_states, resets, commits;
  bool refuse_send, refuse_commit;
  uint32_t next_seq;
  struct {
    autocurve_set_t set;
    uint16_t rev;
    autocurve_params_t params;
    uint32_t seq;
  } last[2]; /* the last SetCurve per set */
  uint32_t last_get;
} fake_t;

static bool fake_set_curve(void *ctx, autocurve_set_t set, uint16_t rev, autocurve_params_t p,
                           uint32_t *seq) {
  fake_t *f = ctx;
  if (f->refuse_send)
    return false;
  ++f->set_curves;
  *seq = ++f->next_seq;
  f->last[set].set = set;
  f->last[set].rev = rev;
  f->last[set].params = p;
  f->last[set].seq = *seq;
  return true;
}
static bool fake_get_state(void *ctx, uint32_t *seq) {
  fake_t *f = ctx;
  ++f->get_states;
  *seq = f->last_get = ++f->next_seq;
  return true;
}
static void fake_reset(void *ctx) { ++((fake_t *)ctx)->resets; }
static bool fake_commit(void *ctx) {
  fake_t *f = ctx;
  ++f->commits;
  return !f->refuse_commit;
}

static fake_t fake;
static autocurve_state_t state;
static autocurve_sync_t sync;

static void setup(void) {
  memset(&fake, 0, sizeof(fake));
  autocurve_defaults(&state);
  autocurve_port_t port = {&fake, fake_set_curve, fake_get_state, fake_reset, fake_commit};
  autocurve_sync_init(&sync, &state, &port);
}

/* What the MCU reports, holding the given revisions of the current snapshots. */
static autocurve_report_t holding(uint16_t auto_rev, uint16_t sleep_rev, bool active) {
  autocurve_report_t r;
  memset(&r, 0, sizeof(r));
  r.power = true;
  r.mode = AUTOCURVE_MODE_AUTO;
  r.curve_active = active;
  r.set[0].rev = auto_rev;
  r.set[0].params = state.set[0].params;
  r.set[1].rev = sleep_rev;
  r.set[1].params = state.set[1].params;
  r.ramp_cmd = active ? 500 : 0;
  return r;
}

/* An eligible session up to both sets confirmed. */
static uint32_t confirmed_session(uint32_t now) {
  autocurve_sync_group_started(&sync);
  autocurve_sync_link(&sync, AUTOCURVE_LINK_ELIGIBLE, now);
  autocurve_report_t first = holding(0, 0, true);
  autocurve_sync_report(&sync, &first, now + 10);
  autocurve_sync_tick(&sync, now + 20);
  assert(fake.set_curves >= 2);
  autocurve_sync_result(&sync, fake.last[0].seq, AUTOCURVE_ACK, now + 30);
  autocurve_sync_result(&sync, fake.last[1].seq, AUTOCURVE_ACK, now + 30);
  autocurve_report_t after = holding(state.set[0].rev, state.set[1].rev, true);
  autocurve_sync_report(&sync, &after, now + 40);
  assert(autocurve_sync_confirmed(&sync, AUTOCURVE_SET_AUTO));
  assert(autocurve_sync_confirmed(&sync, AUTOCURVE_SET_SLEEP));
  return now + 40;
}

static void test_host_states_and_attributes(void) {
  setup();
  autocurve_attrs_t a;
  /* H0: nothing applied, nothing pending, no error. */
  autocurve_sync_link(&sync, AUTOCURVE_LINK_NONE, 0);
  assert(autocurve_sync_host(&sync) == AUTOCURVE_H0);
  a = autocurve_sync_attrs(&sync, 0, false, false);
  assert(a.application == 0 && a.applied.scenario == AUTOCURVE_NO_SCENARIO && !a.pending &&
         !a.error);
  /* Durability fault: 4 in any state. */
  assert(autocurve_sync_attrs(&sync, 0, true, false).error == 4);
  /* H1 and H2: unsupported, no confirmed profile. */
  autocurve_sync_link(&sync, AUTOCURVE_LINK_MIIO, 0);
  assert(autocurve_sync_host(&sync) == AUTOCURVE_H1);
  a = autocurve_sync_attrs(&sync, 0, false, false);
  assert(a.application == 1 && a.applied.scenario == AUTOCURVE_NO_SCENARIO && !a.pending &&
         !a.error);
  autocurve_sync_link(&sync, AUTOCURVE_LINK_INELIGIBLE, 0);
  assert(autocurve_sync_host(&sync) == AUTOCURVE_H2);
  a = autocurve_sync_attrs(&sync, 0, false, false);
  assert(a.application == 1 && a.applied.scenario == AUTOCURVE_NO_SCENARIO && !a.pending &&
         !a.error);
  assert(autocurve_sync_attrs(&sync, 0, true, false).error == 4);
  /* Nothing is sent outside an eligible session. */
  autocurve_sync_group_started(&sync);
  autocurve_sync_tick(&sync, 5000);
  assert(fake.set_curves == 0 && fake.get_states == 0);
  /* H3: pending; error 3 once the first CurveState did not come after three requests. */
  autocurve_sync_link(&sync, AUTOCURVE_LINK_ELIGIBLE, 10000);
  assert(autocurve_sync_host(&sync) == AUTOCURVE_H3);
  a = autocurve_sync_attrs(&sync, 10000, false, false);
  assert(a.pending && a.error == 0);
  autocurve_sync_tick(&sync, 11999);
  assert(fake.get_states == 0);
  for (uint32_t t = 12000; t <= 16000; t += 2000)
    autocurve_sync_tick(&sync, t);
  assert(fake.get_states == 3);
  autocurve_sync_tick(&sync, 17999);
  assert(autocurve_sync_attrs(&sync, 17999, false, false).error == 0);
  autocurve_sync_tick(&sync, 18000);
  assert(fake.get_states == 3 && autocurve_sync_attrs(&sync, 18000, false, false).error == 3);
  /* 25 s without CurveState: the session is reset through the link's recovery. */
  autocurve_sync_tick(&sync, 34999);
  assert(fake.resets == 0);
  autocurve_sync_tick(&sync, 35000);
  assert(fake.resets == 1);
}

static void test_loading(void) {
  setup();
  /* A CurveState before the group started: nothing is written or sent until it starts, then one
   * initialisation. */
  autocurve_sync_link(&sync, AUTOCURVE_LINK_ELIGIBLE, 0);
  autocurve_report_t r = holding(0, 0, true);
  autocurve_sync_report(&sync, &r, 100);
  autocurve_sync_tick(&sync, 200);
  assert(fake.commits == 0 && fake.set_curves == 0 && state.set[0].rev == 0);
  autocurve_sync_group_started(&sync);
  assert(fake.commits == 1 && state.set[0].rev == 1 && state.set[1].rev == 1);
  autocurve_sync_tick(&sync, 300);
  assert(fake.set_curves == 2 && fake.last[0].rev == 1 && fake.last[1].rev == 1);
  assert(fake.last[1].params.cap == 2); /* Quiet */
  autocurve_sync_group_started(&sync);
  autocurve_sync_tick(&sync, 310);
  assert(fake.set_curves == 2 && fake.commits == 1);
  /* An ack alone does not confirm; the CurveState with the same revision and parameters does. */
  autocurve_sync_result(&sync, fake.last[0].seq, AUTOCURVE_ACK, 400);
  autocurve_sync_result(&sync, fake.last[1].seq, AUTOCURVE_ACK, 400);
  assert(!autocurve_sync_confirmed(&sync, AUTOCURVE_SET_AUTO));
  r = holding(1, 0, true);
  autocurve_sync_report(&sync, &r, 450);
  assert(autocurve_sync_confirmed(&sync, AUTOCURVE_SET_AUTO));
  assert(!autocurve_sync_confirmed(&sync, AUTOCURVE_SET_SLEEP));
  /* No CurveState for the other within 500 ms of its ack: GetCurveState, once. */
  autocurve_sync_tick(&sync, 899);
  assert(fake.get_states == 0);
  autocurve_sync_tick(&sync, 900);
  autocurve_sync_tick(&sync, 950);
  assert(fake.get_states == 1);
  r = holding(1, 1, true);
  autocurve_sync_report(&sync, &r, 1000);
  assert(autocurve_sync_confirmed(&sync, AUTOCURVE_SET_SLEEP));
  autocurve_attrs_t a = autocurve_sync_attrs(&sync, 1000, false, false);
  assert(a.application == 4 && !a.pending && a.error == 0 &&
         a.applied.scenario == AUTOCURVE_SCENARIO_HOME &&
         a.applied.index == AUTOCURVE_DAY_STANDARD);

  /* A reconnect reuses the saved revisions and sends both sets again, even when the MCU already
   * holds them. */
  autocurve_sync_link(&sync, AUTOCURVE_LINK_ELIGIBLE, 2000);
  r = holding(1, 1, true);
  autocurve_sync_report(&sync, &r, 2010);
  autocurve_sync_tick(&sync, 2020);
  assert(fake.set_curves == 4 && fake.last[0].rev == 1 && fake.commits == 1);
  /* An answer from the earlier session is ignored. */
  autocurve_sync_result(&sync, 1, AUTOCURVE_NACK_OUT_OF_RANGE, 2030);
  assert(autocurve_sync_attrs(&sync, 2030, false, false).error == 0);

  /* No room for the first revisions: nothing is sent. */
  setup();
  fake.refuse_commit = true;
  autocurve_sync_group_started(&sync);
  autocurve_sync_link(&sync, AUTOCURVE_LINK_ELIGIBLE, 0);
  r = holding(0, 0, true);
  autocurve_sync_report(&sync, &r, 10);
  autocurve_sync_tick(&sync, 20);
  assert(fake.set_curves == 0 && state.set[0].rev == 0);
}

static void test_edits_and_retries(void) {
  setup();
  uint32_t now = confirmed_session(0);
  unsigned sent = fake.set_curves;
  /* An edit in flight: the new revision after the old send ends, never the old one again. */
  state.home = 1;
  autocurve_revise(&state, false);
  autocurve_sync_edit(&sync);
  autocurve_sync_tick(&sync, now + 10);
  assert(fake.set_curves == sent + 1 && fake.last[0].rev == 2);
  state.home = 2;
  autocurve_revise(&state, false);
  autocurve_sync_edit(&sync);
  autocurve_sync_tick(&sync, now + 20);
  assert(fake.set_curves == sent + 1); /* waits for the one in flight */
  state.home = 0;
  autocurve_revise(&state, false); /* a second edit replaces the unsent one */
  autocurve_sync_edit(&sync);
  autocurve_sync_result(&sync, fake.last[0].seq, AUTOCURVE_ACK, now + 30);
  autocurve_sync_tick(&sync, now + 40);
  assert(fake.set_curves == sent + 2 && fake.last[0].rev == 4);
  assert(autocurve_sync_attrs(&sync, now + 40, false, false).pending);
  autocurve_sync_result(&sync, fake.last[0].seq, AUTOCURVE_ACK, now + 50);
  autocurve_report_t r = holding(4, state.set[1].rev, true);
  autocurve_sync_report(&sync, &r, now + 60);
  assert(autocurve_sync_confirmed(&sync, AUTOCURVE_SET_AUTO));
  /* The sleep set was never touched. */
  assert(fake.last[1].rev == 1);

  /* Busy: again after 200 ms, at most five sends; then uncertain, GetCurveState, reconcile. */
  state.night = 2;
  autocurve_revise(&state, false);
  autocurve_sync_edit(&sync);
  now += 100;
  autocurve_sync_tick(&sync, now);
  sent = fake.set_curves;
  for (unsigned i = 0; i < AUTOCURVE_BUSY_TRIES - 1; ++i) {
    autocurve_sync_result(&sync, fake.last[1].seq, AUTOCURVE_NACK_BUSY, now);
    autocurve_sync_tick(&sync, now + 199);
    assert(fake.set_curves == sent + i);
    now += 200;
    autocurve_sync_tick(&sync, now);
    assert(fake.set_curves == sent + i + 1 && fake.last[1].rev == state.set[1].rev);
  }
  unsigned gets = fake.get_states;
  autocurve_sync_result(&sync, fake.last[1].seq, AUTOCURVE_NACK_BUSY, now);
  autocurve_sync_tick(&sync, now + 300);
  assert(fake.get_states == gets + 1 && fake.set_curves == sent + 4);
  assert(autocurve_sync_attrs(&sync, now + 300, false, false).pending);
  /* The snapshot shows the MCU applied it: confirmed without sending again. */
  r = holding(state.set[0].rev, state.set[1].rev, true);
  autocurve_sync_report(&sync, &r, now + 310);
  autocurve_sync_tick(&sync, now + 320);
  assert(autocurve_sync_confirmed(&sync, AUTOCURVE_SET_SLEEP) && fake.set_curves == sent + 4);

  /* A lost ack (timeout): uncertain; the snapshot shows the old revision, so it is sent again with
   * the current revision. */
  state.night = 0;
  autocurve_revise(&state, false);
  autocurve_sync_edit(&sync);
  autocurve_sync_tick(&sync, now + 400);
  uint16_t rev = fake.last[1].rev;
  autocurve_sync_result(&sync, fake.last[1].seq, AUTOCURVE_UNCERTAIN, now + 1400);
  autocurve_sync_tick(&sync, now + 1410);
  r = holding(state.set[0].rev, (uint16_t)(rev - 1), true);
  autocurve_sync_report(&sync, &r, now + 1420);
  autocurve_sync_tick(&sync, now + 1430);
  assert(fake.last[1].rev == rev && state.set[1].rev == rev);

  /* A queue that cannot take the frame: uncertain as well. */
  autocurve_sync_result(&sync, fake.last[1].seq, AUTOCURVE_ACK, now + 1440);
  state.night = 1;
  autocurve_revise(&state, false);
  autocurve_sync_edit(&sync);
  fake.refuse_send = true;
  gets = fake.get_states;
  autocurve_sync_tick(&sync, now + 1500);
  fake.refuse_send = false;
  autocurve_sync_tick(&sync, now + 1510);
  assert(fake.get_states == gets + 1);
}

static void test_errors(void) {
  setup();
  /* S2: the sets get Unsupported; error 2, sent again at the first CurveState with the curve. */
  autocurve_sync_group_started(&sync);
  autocurve_sync_link(&sync, AUTOCURVE_LINK_ELIGIBLE, 0);
  autocurve_report_t r = holding(0, 0, false);
  autocurve_sync_report(&sync, &r, 10);
  assert(autocurve_sync_host(&sync) == AUTOCURVE_S2);
  autocurve_sync_tick(&sync, 20);
  autocurve_sync_result(&sync, fake.last[0].seq, AUTOCURVE_NACK_UNSUPPORTED, 30);
  autocurve_sync_result(&sync, fake.last[1].seq, AUTOCURVE_NACK_UNSUPPORTED, 30);
  autocurve_attrs_t a = autocurve_sync_attrs(&sync, 40, false, false);
  assert(a.error == 2 && a.pending && a.applied.scenario == AUTOCURVE_NO_SCENARIO);
  autocurve_sync_tick(&sync, 50);
  assert(fake.set_curves == 2);
  r = holding(0, 0, false);
  autocurve_sync_report(&sync, &r, 60);
  autocurve_sync_tick(&sync, 70);
  assert(fake.set_curves == 2);
  r = holding(0, 0, true);
  autocurve_sync_report(&sync, &r, 80);
  autocurve_sync_tick(&sync, 90);
  assert(fake.set_curves == 4 && autocurve_sync_host(&sync) == AUTOCURVE_S3);
  /* OutOfRange on the sleep set only: 1; the desired set's error comes first. */
  autocurve_sync_result(&sync, fake.last[0].seq, AUTOCURVE_ACK, 100);
  autocurve_sync_result(&sync, fake.last[1].seq, AUTOCURVE_NACK_OUT_OF_RANGE, 100);
  r = holding(state.set[0].rev, 0, true);
  autocurve_sync_report(&sync, &r, 110);
  assert(autocurve_sync_attrs(&sync, 120, false, false).error == 1);
  /* The error clears with the set's confirmation. */
  state.night = 0;
  autocurve_revise(&state, false);
  autocurve_sync_edit(&sync);
  autocurve_sync_tick(&sync, 130);
  autocurve_sync_result(&sync, fake.last[1].seq, AUTOCURVE_ACK, 140);
  r = holding(state.set[0].rev, state.set[1].rev, true);
  autocurve_sync_report(&sync, &r, 150);
  a = autocurve_sync_attrs(&sync, 160, false, false);
  assert(a.error == 0 && !a.pending);
  /* Durability over everything; a switch in progress is pending. */
  assert(autocurve_sync_attrs(&sync, 160, true, false).error == 4);
  assert(autocurve_sync_attrs(&sync, 160, false, true).pending);
}

static void test_confirmed_away(void) {
  setup();
  state.f_away = state.f_night = true;
  uint32_t now = confirmed_session(0);
  autocurve_assignment_t applied = autocurve_sync_attrs(&sync, now, false, false).applied;
  assert(applied.scenario == AUTOCURVE_SCENARIO_AWAY && applied.index == AUTOCURVE_DAY_SENSITIVE);
  /* The device still runs the confirmed Sleep row while the selected context is Away. */
  autocurve_report_t r = holding(state.set[0].rev, state.set[1].rev, true);
  r.mode = AUTOCURVE_MODE_SLEEP;
  autocurve_sync_report(&sync, &r, now + 1);
  applied = autocurve_sync_attrs(&sync, now + 1, false, false).applied;
  assert(applied.scenario == AUTOCURVE_SCENARIO_SLEEP && applied.index == AUTOCURVE_NIGHT_QUIET);
}

static void test_applied(void) {
  setup();
  uint32_t now = confirmed_session(0);
  autocurve_report_t r = holding(state.set[0].rev, state.set[1].rev, true);
  autocurve_sync_report(&sync, &r, now);
  autocurve_assignment_t applied = autocurve_sync_attrs(&sync, now, false, false).applied;
  assert(applied.scenario == AUTOCURVE_SCENARIO_HOME && applied.index == AUTOCURVE_DAY_STANDARD);
  /* Sleep in use: the sleep set and its snapshot (Quiet). */
  r.mode = AUTOCURVE_MODE_SLEEP;
  autocurve_sync_report(&sync, &r, now);
  applied = autocurve_sync_attrs(&sync, now, false, false).applied;
  assert(applied.scenario == AUTOCURVE_SCENARIO_SLEEP && applied.index == AUTOCURVE_NIGHT_QUIET);
  /* Null when the curve is not the active row, in another mode, off, or the report is stale. */
  r.ramp_cmd = 0;
  autocurve_sync_report(&sync, &r, now);
  assert(autocurve_sync_attrs(&sync, now, false, false).applied.scenario == AUTOCURVE_NO_SCENARIO);
  assert(autocurve_sync_attrs(&sync, now, false, false).application == 2);
  r.ramp_cmd = 400;
  r.mode = 2;
  autocurve_sync_report(&sync, &r, now);
  assert(autocurve_sync_attrs(&sync, now, false, false).applied.scenario == AUTOCURVE_NO_SCENARIO);
  assert(autocurve_sync_attrs(&sync, now, false, false).application == 5);
  r.mode = AUTOCURVE_MODE_AUTO;
  r.power = false;
  autocurve_sync_report(&sync, &r, now);
  assert(autocurve_sync_attrs(&sync, now, false, false).applied.scenario == AUTOCURVE_NO_SCENARIO);
  r.power = true;
  autocurve_sync_report(&sync, &r, now);
  assert(
      autocurve_sync_attrs(&sync, now + AUTOCURVE_SILENCE_MS - 1, false, false).applied.scenario ==
      AUTOCURVE_SCENARIO_HOME);
  assert(autocurve_sync_attrs(&sync, now + AUTOCURVE_SILENCE_MS, false, false).applied.scenario ==
         AUTOCURVE_NO_SCENARIO);
  assert(autocurve_sync_attrs(&sync, now + AUTOCURVE_SILENCE_MS, false, false).application == 0);
  /* Matching revision alone is insufficient if the MCU parameters drift. */
  r.set[0].params.gamma_x100++;
  autocurve_sync_report(&sync, &r, now);
  autocurve_attrs_t drift = autocurve_sync_attrs(&sync, now, false, false);
  assert(drift.pending && drift.application == 3 &&
         drift.applied.scenario == AUTOCURVE_NO_SCENARIO);
  r.set[0].params.gamma_x100--;
  autocurve_sync_report(&sync, &r, now);
  assert(autocurve_sync_attrs(&sync, now, false, false).application == 4);
  /* A revision that is not the confirmed one: null. */
  r.set[0].rev = (uint16_t)(state.set[0].rev + 7);
  autocurve_sync_report(&sync, &r, now);
  assert(autocurve_sync_attrs(&sync, now, false, false).applied.scenario == AUTOCURVE_NO_SCENARIO);
  assert(autocurve_sync_attrs(&sync, now, false, false).application == 3);
  /* Desired set helper. */
  assert(autocurve_desired_set(false, false) == AUTOCURVE_SET_AUTO);
  assert(autocurve_desired_set(false, true) == AUTOCURVE_SET_SLEEP);
  assert(autocurve_desired_set(true, true) == AUTOCURVE_SET_AUTO);
  assert(autocurve_desired_set(true, false) == AUTOCURVE_SET_AUTO);
}

int main(void) {
  test_host_states_and_attributes();
  test_loading();
  test_edits_and_retries();
  test_errors();
  test_confirmed_away();
  test_applied();
  puts("autocurve_sync_test: ok");
  return 0;
}
