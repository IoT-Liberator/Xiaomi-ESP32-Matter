/* Host tests of the MIoT <-> RVC translation (robot/main/rvc_model.c). Run robot/tests/run.sh. */
#include "rvc_model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(cond)                                                                               \
  do {                                                                                            \
    if (!(cond)) {                                                                                \
      fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond);                                  \
      ++failures;                                                                                 \
    }                                                                                             \
  } while (0)

static rvc_miot_t robot(uint8_t status, uint8_t charging) {
  rvc_miot_t m = {0};
  char v[4];
  snprintf(v, sizeof v, "%u", status);
  CHECK(rvc_miot_apply(&m, 2, 1, v));
  snprintf(v, sizeof v, "%u", charging);
  CHECK(rvc_miot_apply(&m, 3, 2, v));
  return m;
}

static rvc_view_t view_of(const rvc_miot_t *m) {
  rvc_task_t task;
  rvc_task_init(&task);
  return rvc_view(m, &task, RVC_OP_STOPPED, 0, NULL);
}

static void test_values(void) {
  rvc_miot_t m = {0};
  CHECK(rvc_miot_apply(&m, 2, 1, "2") && m.status == 2 && (m.have & RVC_HAVE_STATUS));
  CHECK(!rvc_miot_apply(&m, 2, 1, "7"));
  CHECK(!rvc_miot_apply(&m, 2, 1, "0"));
  CHECK(!rvc_miot_apply(&m, 2, 1, "2.0"));
  CHECK(!rvc_miot_apply(&m, 2, 1, "\"2\""));
  CHECK(!rvc_miot_apply(&m, 3, 1, "101"));
  CHECK(rvc_miot_apply(&m, 3, 1, "100") && m.battery == 100);
  CHECK(rvc_miot_apply(&m, 16, 1, "true") && m.mop);
  CHECK(rvc_miot_apply(&m, 16, 1, "0") && !m.mop);
  CHECK(!rvc_miot_apply(&m, 9, 1, "5")); /* not owned */
  CHECK(rvc_miot_accepts(9, 1, "5"));    /* ...and not refused */
  CHECK(!rvc_miot_accepts(2, 2, "13"));
  CHECK(rvc_miot_accepts(2, 2, "12"));
}

static void test_states(void) {
  struct {
    uint8_t status, charging, op;
  } rows[] = {
      {1, 0, RVC_OP_STOPPED},  {1, 1, RVC_OP_CHARGING}, {1, 2, RVC_OP_DOCKED},
      {2, 0, RVC_OP_RUNNING},  {3, 0, RVC_OP_PAUSED},   {4, 0, RVC_OP_ERROR},
      {5, 1, RVC_OP_CHARGING}, {5, 2, RVC_OP_DOCKED},   {5, 0, RVC_OP_DOCKED},
      {6, 0, RVC_OP_SEEKING_CHARGER},
  };
  for (size_t i = 0; i < sizeof rows / sizeof rows[0]; ++i) {
    rvc_miot_t m = robot(rows[i].status, rows[i].charging);
    rvc_view_t v = view_of(&m);
    CHECK(v.op_state == rows[i].op);
  }
  rvc_miot_t unknown = {0};
  CHECK(view_of(&unknown).op_state == RVC_OP_STOPPED);
  CHECK(view_of(&unknown).run_mode == RVC_RUN_IDLE);
}

static void test_errors(void) {
  rvc_miot_t m = robot(4, 0);
  CHECK(rvc_miot_apply(&m, 2, 2, "12"));
  rvc_view_t v = view_of(&m);
  CHECK(v.error == RVC_ERR_STUCK);
  CHECK(rvc_miot_apply(&m, 2, 2, "0"));
  CHECK(view_of(&m).error == RVC_ERR_UNABLE_TO_COMPLETE);
  CHECK(rvc_error_of_fault(1) == RVC_ERR_WHEELS_JAMMED);
  CHECK(rvc_error_of_fault(4) == RVC_ERR_LOW_BATTERY);
  CHECK(rvc_error_of_fault(9) == RVC_ERR_DUST_BIN_MISSING);
  CHECK(rvc_error_of_fault(11) == RVC_ERR_WATER_TANK_EMPTY);
  CHECK(rvc_error_of_fault(200) == RVC_ERR_UNABLE_TO_COMPLETE);
  /* A fault outside Error is not an error state. */
  rvc_miot_t idle = robot(1, 0);
  CHECK(rvc_miot_apply(&idle, 2, 2, "5"));
  CHECK(view_of(&idle).error == RVC_ERR_NONE);
}

static void test_task(void) {
  rvc_task_t task;
  rvc_task_init(&task);
  rvc_transition_t t;
  rvc_miot_t m = robot(2, 0);
  CHECK(rvc_miot_apply(&m, 2, 4, "3"));
  rvc_view_t v = rvc_view(&m, &task, RVC_OP_DOCKED, 100, &t);
  CHECK(task.active && v.run_mode == RVC_RUN_EDGE && !t.completed);
  m.status = 3;
  v = rvc_view(&m, &task, v.op_state, 160, &t);
  CHECK(v.op_state == RVC_OP_PAUSED && v.run_mode == RVC_RUN_EDGE);
  m.status = 2;
  v = rvc_view(&m, &task, v.op_state, 190, &t);
  m.status = 6;
  v = rvc_view(&m, &task, v.op_state, 400, &t);
  CHECK(v.op_state == RVC_OP_SEEKING_CHARGER && v.run_mode == RVC_RUN_EDGE && !t.completed);
  m.status = 5;
  m.charging = 1;
  v = rvc_view(&m, &task, v.op_state, 460, &t);
  CHECK(v.op_state == RVC_OP_CHARGING && v.run_mode == RVC_RUN_IDLE);
  CHECK(t.completed && t.error == RVC_ERR_NONE && t.total_s == 360 && t.paused_s == 30);
  CHECK(!task.active);
  /* Only once. */
  v = rvc_view(&m, &task, v.op_state, 470, &t);
  CHECK(!t.completed);
}

static void test_error_event(void) {
  rvc_task_t task;
  rvc_task_init(&task);
  rvc_transition_t t;
  rvc_miot_t m = robot(2, 0);
  rvc_view_t v = rvc_view(&m, &task, RVC_OP_STOPPED, 0, &t);
  m.status = 4;
  CHECK(rvc_miot_apply(&m, 2, 2, "1"));
  v = rvc_view(&m, &task, v.op_state, 10, &t);
  CHECK(t.error_raised && v.error == RVC_ERR_WHEELS_JAMMED && v.run_mode == RVC_RUN_AUTO);
  v = rvc_view(&m, &task, v.op_state, 12, &t);
  CHECK(!t.error_raised);
  m.status = 1;
  m.fault = 0;
  v = rvc_view(&m, &task, v.op_state, 30, &t);
  CHECK(t.completed && t.error == RVC_ERR_WHEELS_JAMMED);
}

static void test_delayed_fault(void) {
  rvc_task_t task;
  rvc_task_init(&task);
  rvc_transition_t t;
  rvc_miot_t m = robot(4, 0);
  CHECK(rvc_miot_apply(&m, 2, 2, "0"));
  rvc_view_t v = rvc_view(&m, &task, RVC_OP_STOPPED, 1, &t);
  CHECK(t.error_raised && v.error == RVC_ERR_UNABLE_TO_COMPLETE);
  rvc_plan_t p = rvc_plan_run_mode(&m, &v, RVC_RUN_AUTO);
  CHECK(p.count == 0 && p.mode_status == RVC_MODE_GENERIC_FAILURE);
  CHECK(rvc_miot_apply(&m, 2, 2, "10"));
  v = rvc_view(&m, &task, v.op_state, 2, &t);
  CHECK(t.error_raised && v.error == RVC_ERR_UNABLE_TO_COMPLETE);
  v = rvc_view(&m, &task, v.op_state, 3, &t);
  CHECK(!t.error_raised);
  CHECK(rvc_miot_apply(&m, 2, 2, "1"));
  v = rvc_view(&m, &task, v.op_state, 4, &t);
  CHECK(t.error_raised && v.error == RVC_ERR_WHEELS_JAMMED);
  CHECK(rvc_miot_apply(&m, 2, 2, "2"));
  v = rvc_view(&m, &task, v.op_state, 5, &t);
  CHECK(t.error_raised && v.error == RVC_ERR_WHEELS_JAMMED);
  v = rvc_view(&m, &task, v.op_state, 6, &t);
  CHECK(!t.error_raised);
  m.status = 1;
  v = rvc_view(&m, &task, v.op_state, 7, &t);
  CHECK(v.error == RVC_ERR_NONE && !t.error_raised);
}

static void test_run_plans(void) {
  rvc_miot_t docked = robot(5, 2);
  rvc_view_t v = view_of(&docked);
  rvc_plan_t p = rvc_plan_run_mode(&docked, &v, RVC_RUN_SPOT);
  CHECK(p.count == 2 && p.req[0].kind == RVC_REQ_SET && p.req[0].siid == 2 && p.req[0].id == 4 &&
        p.req[0].value == 2 && p.req[1].kind == RVC_REQ_ACTION && p.req[1].siid == 2 &&
        p.req[1].id == 1);
  p = rvc_plan_run_mode(&docked, &v, RVC_RUN_IDLE);
  CHECK(p.count == 0 && p.mode_status == RVC_MODE_SUCCESS);

  rvc_task_t task;
  rvc_task_init(&task);
  rvc_miot_t running = robot(2, 0);
  CHECK(rvc_miot_apply(&running, 2, 4, "1"));
  v = rvc_view(&running, &task, RVC_OP_STOPPED, 0, NULL);
  p = rvc_plan_run_mode(&running, &v, RVC_RUN_EDGE);
  CHECK(p.count == 0 && p.mode_status == RVC_MODE_INVALID_IN_MODE);
  p = rvc_plan_run_mode(&running, &v, RVC_RUN_AUTO);
  CHECK(p.count == 0 && p.mode_status == RVC_MODE_SUCCESS);
  p = rvc_plan_run_mode(&running, &v, RVC_RUN_IDLE);
  CHECK(p.count == 1 && p.req[0].siid == 2 && p.req[0].id == 2);

  running.status = 3;
  v = rvc_view(&running, &task, v.op_state, 5, NULL);
  p = rvc_plan_run_mode(&running, &v, RVC_RUN_AUTO);
  CHECK(p.count == 1 && p.req[0].siid == 2 && p.req[0].id == 1);

  running.status = 6;
  v = rvc_view(&running, &task, v.op_state, 9, NULL);
  p = rvc_plan_run_mode(&running, &v, RVC_RUN_IDLE);
  CHECK(p.count == 1 && p.req[0].siid == 13 && p.req[0].id == 2);

  rvc_miot_t error = robot(4, 0);
  CHECK(rvc_miot_apply(&error, 2, 2, "4"));
  v = view_of(&error);
  p = rvc_plan_run_mode(&error, &v, RVC_RUN_AUTO);
  CHECK(p.count == 0 && p.mode_status == RVC_MODE_BATTERY_LOW);
}

static void test_op_plans(void) {
  rvc_miot_t m = robot(2, 0);
  rvc_view_t v = view_of(&m);
  rvc_plan_t p = rvc_plan_pause(&v);
  CHECK(p.count == 1 && p.req[0].siid == 2 && p.req[0].id == 2);
  p = rvc_plan_resume(&v);
  CHECK(p.count == 0 && p.op_error == RVC_ERR_COMMAND_INVALID_IN_STATE);
  p = rvc_plan_go_home(&v);
  CHECK(p.count == 1 && p.req[0].siid == 13 && p.req[0].id == 1);
  m.status = 3;
  v = view_of(&m);
  p = rvc_plan_resume(&v);
  CHECK(p.count == 1 && p.req[0].siid == 2 && p.req[0].id == 1);
  m = robot(5, 2);
  v = view_of(&m);
  CHECK(rvc_plan_go_home(&v).op_error == RVC_ERR_COMMAND_INVALID_IN_STATE);
  p = rvc_plan_identify();
  CHECK(p.count == 1 && p.req[0].siid == 6 && p.req[0].id == 1);
}

static void test_clean_modes(void) {
  rvc_miot_t m = robot(5, 2);
  rvc_view_t v = view_of(&m);
  CHECK(!v.clean_known);
  CHECK(rvc_miot_apply(&m, 2, 6, "3"));
  v = view_of(&m);
  CHECK(v.clean_known && v.clean_mode == 3);
  rvc_plan_t p = rvc_plan_clean_mode(&v, 0);
  CHECK(p.count == 1 && p.req[0].kind == RVC_REQ_SET && p.req[0].id == 6 && p.req[0].value == 0);
  m.status = 2;
  v = view_of(&m);
  CHECK(rvc_plan_clean_mode(&v, 1).mode_status == RVC_MODE_CLEANING_IN_PROGRESS);
  const rvc_mode_info_t *dry = rvc_clean_mode_info(0, false), *wet = rvc_clean_mode_info(0, true);
  CHECK(dry && wet && dry->tag_count == 2 && wet->tag_count == 3 && wet->tags[1] == RVC_TAG_MOP);
  CHECK(!rvc_clean_mode_info(4, false));
}

static void test_run_mode_list(void) {
  /* Alphabetical labels; exactly one Idle; every other mode Cleaning. */
  for (uint8_t i = 0; i + 1 < RVC_RUN_COUNT; ++i)
    CHECK(strcmp(rvc_run_mode_info(i)->label, rvc_run_mode_info(i + 1)->label) < 0);
  unsigned idle = 0;
  for (uint8_t i = 0; i < RVC_RUN_COUNT; ++i) {
    const rvc_mode_info_t *info = rvc_run_mode_info(i);
    if (info->tags[0] == RVC_TAG_IDLE) {
      ++idle;
      CHECK(rvc_run_mode_miot(i) == 0);
    } else {
      CHECK(info->tags[0] == RVC_TAG_CLEANING && rvc_run_mode_miot(i) != 0);
    }
  }
  CHECK(idle == 1);
}

static void test_battery_and_poll(void) {
  CHECK(rvc_battery_half_percent(57) == 114);
  CHECK(rvc_battery_half_percent(100) == 200);
  CHECK(rvc_battery_charge_level(10) == 2 && rvc_battery_charge_level(20) == 1 &&
        rvc_battery_charge_level(21) == 0);
  rvc_miot_t m = {0};
  CHECK(rvc_battery_charge_state(&m) == 0);
  CHECK(rvc_miot_apply(&m, 3, 2, "0") && rvc_battery_charge_state(&m) == 3);
  const rvc_prop_id_t *ids;
  CHECK(rvc_poll_batch(0, &ids) == 3 && ids[0].piid == 4);
  CHECK(rvc_poll_batch(1, &ids) == 5 && ids[0].siid == 2 && ids[0].piid == 1);
  rvc_miot_t r = robot(2, 0);
  rvc_view_t v = view_of(&r);
  CHECK(rvc_poll_interval_s(&v) == 2);
  r = robot(5, 2);
  v = view_of(&r);
  CHECK(rvc_poll_interval_s(&v) == 10);
}

int main(void) {
  test_values();
  test_states();
  test_errors();
  test_task();
  test_error_event();
  test_delayed_fault();
  test_run_plans();
  test_op_plans();
  test_clean_modes();
  test_run_mode_list();
  test_battery_and_poll();
  if (failures) {
    fprintf(stderr, "%d failure(s)\n", failures);
    return 1;
  }
  puts("rvc_model: all tests passed");
  return 0;
}
