/* Exercise the isolated peer with the normal parser, profile and Matter command planner. */
#include "bench_peer.h"
#include "miot_protocol.h"
#include "rvc_model.h"
#include "rvc_spec.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static miot_protocol_t engine;
static rvc_miot_t state;
static rvc_task_t task;
static rvc_view_t view;
static rvc_transition_t transition;
static uint32_t now;
static unsigned completed;
static miot_outcome_t outcome;
static int32_t status_code;

static bool receive(void *context, const char *line, size_t n) {
  (void)context;
  return bench_peer_receive(line, n, now);
}

static bool validate(void *context, const miot_property_t *p) {
  (void)context;
  return rvc_spec_report(p);
}

static bool request(void *context, miot_operation_t op, const miot_property_t *p) {
  (void)context;
  return rvc_spec_request(op, p);
}

static void apply(void *context, const miot_property_t *p) {
  (void)context;
  assert(rvc_miot_apply(&state, p->siid, p->piid, p->value));
}

static void finish(void *context, const miot_request_t *r, miot_outcome_t result,
                   const int32_t *codes) {
  (void)context;
  assert(codes && r->count);
  outcome = result;
  status_code = codes[0];
  ++completed;
}

static unsigned step(uint32_t elapsed) {
  now += elapsed;
  miot_protocol_tick(&engine, now);
  char frame[BENCH_PEER_FRAME_MAX];
  size_t n;
  unsigned sent = 0;
  while ((n = bench_peer_next(frame, sizeof frame, now))) {
    assert(++sent <= 3); /* get_down, result, notification */
    assert(frame[n - 1] == '\r' && !memchr(frame, '\r', n - 1));
    assert(miot_protocol_feed(&engine, (const uint8_t *)frame, n, now) == n);
  }
  assert(!engine.desynchronized && !engine.malformed_lines && !engine.active);
  view = rvc_view(&state, &task, view.op_state, now / 1000, &transition);
  return sent;
}

static void run(rvc_plan_t plan) {
  assert(plan.count && !plan.mode_status && !plan.op_error);
  for (size_t i = 0; i < plan.count; ++i) {
    const rvc_req_t *q = &plan.req[i];
    miot_property_t p = {.siid = q->siid, .piid = q->id};
    miot_operation_t op = q->kind == RVC_REQ_SET ? MIOT_SET : MIOT_ACTION;
    if (op == MIOT_SET)
      snprintf(p.value, sizeof p.value, "%u", q->value);
    unsigned before = completed;
    assert(miot_protocol_enqueue(&engine, op, &p, 1, now));
    assert(step(500) >= 2);
    assert(completed == before + 1 && outcome == MIOT_DONE && !status_code);
  }
}

static void test_protocol(void) {
  miot_callbacks_t cb = {.write = receive,
                         .validate = validate,
                         .validate_request = request,
                         .property = apply,
                         .complete = finish};
  bench_peer_init();
  rvc_task_init(&task);
  miot_protocol_init(&engine, &cb, NULL, now);
  assert(miot_protocol_network(&engine, "local"));
  assert(step(0) == 2 && state.have == 0xff && state.battery == 84);
  assert(!state.mop && !state.fault && view.op_state == RVC_OP_STOPPED);
  assert(state.mode == 1 && state.water == 2 && state.fan == 1 && state.charging == 0);
  assert(step(499) == 0 && step(1) == 1);
  miot_property_t batch[] = {{2, 1, ""}, {2, 2, ""}, {2, 4, ""}, {2, 5, ""},
                             {2, 6, ""}, {3, 1, ""}, {3, 2, ""}, {16, 1, ""}};
  assert(miot_protocol_enqueue(&engine, MIOT_GET, batch, 8, now));
  assert(step(500) == 2 && completed == 1 && outcome == MIOT_DONE);
  assert(engine.cache_count == 8);
  assert(!strcmp(miot_protocol_cached(&engine, 3, 1)->property.value, "84"));
  puts("PASS real parser, startup report, 500 ms polling, network change and eight-property GET");

  run(rvc_plan_clean_mode(&view, 3));
  assert(view.clean_mode == 3 && !state.mop);
  run(rvc_plan_run_mode(&state, &view, RVC_RUN_EDGE));
  assert(view.op_state == RVC_OP_RUNNING && view.run_mode == RVC_RUN_EDGE && state.mode == 3);
  run(rvc_plan_pause(&view));
  assert(view.op_state == RVC_OP_PAUSED);
  run(rvc_plan_resume(&view));
  assert(view.op_state == RVC_OP_RUNNING && view.run_mode == RVC_RUN_EDGE);
  run(rvc_plan_identify());
  assert(view.op_state == RVC_OP_RUNNING);
  run(rvc_plan_go_home(&view));
  assert(view.op_state == RVC_OP_SEEKING_CHARGER);
  run(rvc_plan_pause(&view));
  assert(view.op_state == RVC_OP_PAUSED);
  step(12000);
  assert(view.op_state == RVC_OP_PAUSED);
  run(rvc_plan_go_home(&view));
  for (int i = 1; i < 24; ++i)
    assert(step(500) == 1 && view.op_state == RVC_OP_SEEKING_CHARGER);
  assert(step(500) == 2 && view.op_state == RVC_OP_CHARGING && state.charging == 1);
  assert(transition.completed && !transition.error);
  puts("PASS Max, Edge, Pause, Resume, Identify, cancel GoHome, 12 s to Charging and completion");

  miot_property_t dock = {13, 1, ""};
  assert(miot_protocol_enqueue(&engine, MIOT_ACTION, &dock, 1, now));
  assert(step(500) == 2 && outcome == MIOT_REJECTED && status_code == -4003);
  assert(view.op_state == RVC_OP_CHARGING);
  miot_property_t extra = {9, 1, ""};
  assert(miot_protocol_enqueue(&engine, MIOT_GET, &extra, 1, now));
  assert(step(500) == 2 && outcome == MIOT_REJECTED && status_code == -4003);
  assert(!engine.diagnostics.rx_errors && !engine.diagnostics.expired_requests);
  puts("PASS unsupported telemetry and repeated dock refused without state change");
}

static void expect_frame(uint32_t t, const char *expected) {
  char line[BENCH_PEER_FRAME_MAX];
  assert(!bench_peer_next(line, strlen(expected) - 1, t));
  size_t n = bench_peer_next(line, sizeof line, t);
  assert(n == strlen(expected) && !memcmp(line, expected, n));
}

static void test_frames(void) {
  bench_peer_init();
  char frame[BENCH_PEER_FRAME_MAX];
  uint32_t t = UINT32_MAX - 400;
  expect_frame(t, "get_down\r");
  assert(!bench_peer_next(frame, sizeof frame, t + 499));
  char command[] = "down set_properties 2 4 2 2 5 0 2 6 0\r";
  assert(bench_peer_receive(command, sizeof command - 1, t));
  memset(command, 'x', sizeof command);
  expect_frame(t, "result 2 4 0 2 5 -4003 2 6 0\r");
  assert(!bench_peer_next(frame, sizeof frame, t));
  assert(bench_peer_receive("ok\r", 3, t));
  expect_frame(t, "properties_changed 2 1 1 2 2 0 2 4 2 2 5 2 2 6 0 3 1 84 3 2 0 16 1 0\r");
  assert(bench_peer_receive("ok\r", 3, t));
  expect_frame(t + 500, "get_down\r");
  const char *bad[] = {"down get_properties 2 1", "down action 2 1 9\r",
                       "down set_properties 2 4 3 3\r", "down get_properties 65536 1\r",
                       "down get_properties 1 1 1 2 1 3 1 4 1 5 1 6 1 7 1 8 1 9\r"};
  for (size_t i = 0; i < sizeof bad / sizeof *bad; ++i)
    assert(!bench_peer_receive(bad[i], strlen(bad[i]), t + 500));
  const char query[] = "down get_properties 2 1 2 4\r";
  assert(bench_peer_receive(query, sizeof query - 1, t + 500));
  expect_frame(t + 500, "result 2 1 0 1 2 4 0 2\r");
  puts(
      "PASS volatile state, result before report, bounded buffers, malformed input and clock wrap");
}

int main(void) {
  test_frames();
  test_protocol();
  return 0;
}
