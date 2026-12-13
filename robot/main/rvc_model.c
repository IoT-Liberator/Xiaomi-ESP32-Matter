#include "rvc_model.h"

#include <stdlib.h>
#include <string.h>

/* ---- MIoT values ------------------------------------------------------------------------- */

typedef struct {
  uint16_t siid, piid;
  uint8_t min, max;
  uint16_t have;
} rvc_spec_t;

/* The properties this build reads, with the published spec's ranges. 16.1 is a uint8 0..1 in
 * the spec; true/false is accepted too, as the MCU may spell it either way. */
static const rvc_spec_t specs[] = {
    {2, 1, 1, 6, RVC_HAVE_STATUS},    {2, 2, 0, 12, RVC_HAVE_FAULT},  {2, 4, 1, 3, RVC_HAVE_MODE},
    {2, 5, 1, 3, RVC_HAVE_WATER},     {2, 6, 0, 3, RVC_HAVE_FAN},     {3, 1, 0, 100, RVC_HAVE_BATTERY},
    {3, 2, 0, 2, RVC_HAVE_CHARGING},  {16, 1, 0, 1, RVC_HAVE_MOP},
};

static const rvc_spec_t *spec_of(uint16_t siid, uint16_t piid) {
  for (size_t i = 0; i < sizeof specs / sizeof specs[0]; ++i)
    if (specs[i].siid == siid && specs[i].piid == piid)
      return &specs[i];
  return NULL;
}

/* An unsigned decimal integer of at most three digits, or true/false (as 1/0). */
static bool parse_small(const char *value, unsigned *out) {
  if (!value || !*value)
    return false;
  if (!strcmp(value, "true") || !strcmp(value, "false")) {
    *out = value[0] == 't';
    return true;
  }
  size_t n = strlen(value);
  if (n > 3)
    return false;
  unsigned v = 0;
  for (size_t i = 0; i < n; ++i) {
    if (value[i] < '0' || value[i] > '9')
      return false;
    v = v * 10 + (unsigned)(value[i] - '0');
  }
  *out = v;
  return true;
}

static bool parse_owned(const rvc_spec_t *spec, const char *value, unsigned *out) {
  return parse_small(value, out) && *out >= spec->min && *out <= spec->max;
}

bool rvc_miot_accepts(uint16_t siid, uint16_t piid, const char *value) {
  const rvc_spec_t *spec = spec_of(siid, piid);
  unsigned v;
  return !spec || parse_owned(spec, value, &v);
}

bool rvc_miot_apply(rvc_miot_t *miot, uint16_t siid, uint16_t piid, const char *value) {
  const rvc_spec_t *spec = spec_of(siid, piid);
  unsigned v;
  if (!miot || !spec || !parse_owned(spec, value, &v))
    return false;
  switch (spec->have) {
  case RVC_HAVE_STATUS: miot->status = (uint8_t)v; break;
  case RVC_HAVE_FAULT: miot->fault = (uint8_t)v; break;
  case RVC_HAVE_MODE: miot->mode = (uint8_t)v; break;
  case RVC_HAVE_WATER: miot->water = (uint8_t)v; break;
  case RVC_HAVE_FAN: miot->fan = (uint8_t)v; break;
  case RVC_HAVE_BATTERY: miot->battery = (uint8_t)v; break;
  case RVC_HAVE_CHARGING: miot->charging = (uint8_t)v; break;
  case RVC_HAVE_MOP: miot->mop = v != 0; break;
  default: return false;
  }
  miot->have |= spec->have;
  return true;
}

/* ---- Operational state and errors ---------------------------------------------------------- */

static const uint8_t op_states[RVC_OP_STATE_COUNT] = {
    RVC_OP_STOPPED, RVC_OP_RUNNING,  RVC_OP_PAUSED, RVC_OP_ERROR,
    RVC_OP_SEEKING_CHARGER, RVC_OP_CHARGING, RVC_OP_DOCKED,
};
uint8_t rvc_op_state_at(size_t index) { return index < RVC_OP_STATE_COUNT ? op_states[index] : 0xFF; }

/* Fault 2.2 (labels of the zh_cn table where the English one is unclear). */
static const struct {
  uint8_t error;
  uint8_t refusal; /* RVC Run Mode ChangeToMode status while the fault stands */
  const char *label;
} faults[] = {
    [0] = {RVC_ERR_NONE, RVC_MODE_SUCCESS, "No fault"},
    [1] = {RVC_ERR_WHEELS_JAMMED, RVC_MODE_STUCK, "Left wheel"},
    [2] = {RVC_ERR_WHEELS_JAMMED, RVC_MODE_STUCK, "Right wheel"},
    [3] = {RVC_ERR_NAVIGATION_SENSOR_OBSCURED, RVC_MODE_GENERIC_FAILURE, "Cliff sensor"},
    [4] = {RVC_ERR_LOW_BATTERY, RVC_MODE_BATTERY_LOW, "Low battery"},
    [5] = {RVC_ERR_STUCK, RVC_MODE_STUCK, "Bumper"},
    [6] = {RVC_ERR_BRUSH_JAMMED, RVC_MODE_GENERIC_FAILURE, "Main brush"},
    [7] = {RVC_ERR_BRUSH_JAMMED, RVC_MODE_GENERIC_FAILURE, "Side brush"},
    [8] = {RVC_ERR_UNABLE_TO_COMPLETE, RVC_MODE_GENERIC_FAILURE, "Fan motor"},
    [9] = {RVC_ERR_DUST_BIN_MISSING, RVC_MODE_DUST_BIN_MISSING, "2-in-1 tank missing"},
    [10] = {RVC_ERR_UNABLE_TO_COMPLETE, RVC_MODE_GENERIC_FAILURE, "Charging fault"},
    [11] = {RVC_ERR_WATER_TANK_EMPTY, RVC_MODE_WATER_TANK_EMPTY, "Water low"},
    [12] = {RVC_ERR_STUCK, RVC_MODE_STUCK, "Robot lifted"},
};
#define FAULT_COUNT (sizeof faults / sizeof faults[0])

uint8_t rvc_error_of_fault(uint8_t fault) {
  return fault < FAULT_COUNT ? faults[fault].error : RVC_ERR_UNABLE_TO_COMPLETE;
}
const char *rvc_fault_label(uint8_t fault) {
  return fault < FAULT_COUNT ? faults[fault].label : "Unknown fault";
}
static uint8_t refusal_of_fault(uint8_t fault) {
  return fault && fault < FAULT_COUNT ? faults[fault].refusal : RVC_MODE_GENERIC_FAILURE;
}

/* ---- Modes ---------------------------------------------------------------------------------- */

static const rvc_mode_info_t run_modes[RVC_RUN_COUNT] = {
    [RVC_RUN_AUTO] = {"Auto clean", {RVC_TAG_CLEANING, RVC_TAG_AUTO}, 2},
    [RVC_RUN_EDGE] = {"Edge clean", {RVC_TAG_CLEANING}, 1},
    [RVC_RUN_IDLE] = {"Idle", {RVC_TAG_IDLE}, 1},
    [RVC_RUN_SPOT] = {"Spot clean", {RVC_TAG_CLEANING}, 1},
};
const rvc_mode_info_t *rvc_run_mode_info(uint8_t mode) {
  return mode < RVC_RUN_COUNT ? &run_modes[mode] : NULL;
}
uint8_t rvc_run_mode_miot(uint8_t mode) {
  switch (mode) {
  case RVC_RUN_AUTO: return 1;
  case RVC_RUN_SPOT: return 2;
  case RVC_RUN_EDGE: return 3;
  default: return 0;
  }
}
static uint8_t run_mode_of_miot(const rvc_miot_t *miot) {
  if (!(miot->have & RVC_HAVE_MODE))
    return RVC_RUN_AUTO;
  return miot->mode == 2 ? RVC_RUN_SPOT : miot->mode == 3 ? RVC_RUN_EDGE : RVC_RUN_AUTO;
}

/* Suction 2.6; with the mop module in, every level also mops (16.1). */
static const rvc_mode_info_t clean_vacuum[RVC_CLEAN_COUNT] = {
    {"Quiet", {RVC_TAG_VACUUM, RVC_TAG_QUIET}, 2},
    {"Standard", {RVC_TAG_VACUUM, RVC_TAG_AUTO}, 2},
    {"Medium", {RVC_TAG_VACUUM}, 1},
    {"Max", {RVC_TAG_VACUUM, RVC_TAG_MAX}, 2},
};
static const rvc_mode_info_t clean_mop[RVC_CLEAN_COUNT] = {
    {"Quiet", {RVC_TAG_VACUUM, RVC_TAG_MOP, RVC_TAG_QUIET}, 3},
    {"Standard", {RVC_TAG_VACUUM, RVC_TAG_MOP, RVC_TAG_AUTO}, 3},
    {"Medium", {RVC_TAG_VACUUM, RVC_TAG_MOP}, 2},
    {"Max", {RVC_TAG_VACUUM, RVC_TAG_MOP, RVC_TAG_MAX}, 3},
};
const rvc_mode_info_t *rvc_clean_mode_info(uint8_t mode, bool mop) {
  if (mode >= RVC_CLEAN_COUNT)
    return NULL;
  return mop ? &clean_mop[mode] : &clean_vacuum[mode];
}

/* ---- The view and the task ------------------------------------------------------------------ */

void rvc_task_init(rvc_task_t *task) { memset(task, 0, sizeof *task); }

static uint8_t op_state_of(const rvc_miot_t *miot) {
  if (!(miot->have & RVC_HAVE_STATUS))
    return RVC_OP_STOPPED;
  bool charging_known = miot->have & RVC_HAVE_CHARGING;
  switch (miot->status) {
  case 1: /* Idle: on the dock when the battery says so */
    if (charging_known && miot->charging == 1)
      return RVC_OP_CHARGING;
    if (charging_known && miot->charging == 2)
      return RVC_OP_DOCKED;
    return RVC_OP_STOPPED;
  case 2: return RVC_OP_RUNNING;
  case 3: return RVC_OP_PAUSED;
  case 4: return RVC_OP_ERROR;
  case 5: /* Charging: a full battery on the dock is Docked */
    return charging_known && miot->charging == 1 ? RVC_OP_CHARGING : RVC_OP_DOCKED;
  case 6: return RVC_OP_SEEKING_CHARGER;
  default: return RVC_OP_STOPPED;
  }
}

static bool at_rest(uint8_t op) {
  return op == RVC_OP_STOPPED || op == RVC_OP_CHARGING || op == RVC_OP_DOCKED;
}

rvc_view_t rvc_view(const rvc_miot_t *miot, rvc_task_t *task, uint8_t previous_op_state,
                    uint32_t now_s, rvc_transition_t *transition) {
  rvc_view_t view = {0};
  rvc_transition_t t = {0};
  view.op_state = op_state_of(miot);
  if (view.op_state == RVC_OP_ERROR) {
    uint8_t fault = (miot->have & RVC_HAVE_FAULT) ? miot->fault : 0;
    /* Error with fault 0 is still an error: the MCU says so without saying why. */
    view.error = fault ? rvc_error_of_fault(fault) : RVC_ERR_UNABLE_TO_COMPLETE;
  }

  /* The task: opens at the first sweep, its pauses are timed, it closes at rest. */
  if (view.op_state == RVC_OP_RUNNING && !task->active) {
    task->active = true;
    task->run_mode = run_mode_of_miot(miot);
    task->started_s = now_s;
    task->paused_s = 0;
    task->paused = false;
    task->last_error = RVC_ERR_NONE;
  }
  if (task->active) {
    bool pausing = view.op_state == RVC_OP_PAUSED;
    if (pausing && !task->paused) {
      task->paused = true;
      task->pause_began_s = now_s;
    } else if (!pausing && task->paused) {
      task->paused = false;
      task->paused_s += now_s - task->pause_began_s;
    }
    if (view.error)
      task->last_error = view.error;
    if (at_rest(view.op_state)) {
      t.completed = true;
      t.error = task->last_error;
      t.total_s = now_s - task->started_s;
      t.paused_s = task->paused_s;
      task->active = false;
    }
  }

  view.run_mode = task->active ? task->run_mode : RVC_RUN_IDLE;
  if (miot->have & RVC_HAVE_FAN) {
    view.clean_mode = miot->fan;
    view.clean_known = true;
  }
  /* Fault details may arrive later than status. Two different native causes
   * can map to the same Matter error ID (e.g. left and right wheel). */
  uint8_t fault = (miot->have & RVC_HAVE_FAULT) ? miot->fault : 0;
  t.error_raised = view.op_state == RVC_OP_ERROR &&
                   (previous_op_state != RVC_OP_ERROR || fault != task->reported_fault);
  task->reported_fault = view.op_state == RVC_OP_ERROR ? fault : 0;
  if (transition)
    *transition = t;
  return view;
}

/* ---- Commands -------------------------------------------------------------------------------- */

static rvc_plan_t action(uint16_t siid, uint16_t aiid) {
  rvc_plan_t plan = {0};
  plan.req[0] = (rvc_req_t){RVC_REQ_ACTION, siid, aiid, 0};
  plan.count = 1;
  return plan;
}
static rvc_plan_t refuse_mode(uint8_t status) {
  rvc_plan_t plan = {0};
  plan.mode_status = status;
  return plan;
}
static rvc_plan_t refuse_op(uint8_t error) {
  rvc_plan_t plan = {0};
  plan.op_error = error;
  return plan;
}

rvc_plan_t rvc_plan_run_mode(const rvc_miot_t *miot, const rvc_view_t *view, uint8_t mode) {
  rvc_plan_t none = {0};
  if (mode >= RVC_RUN_COUNT)
    return refuse_mode(RVC_MODE_GENERIC_FAILURE);
  uint8_t op = view->op_state;
  if (mode == RVC_RUN_IDLE) {
    /* Stop: stop-sweeping (2.2) while it works, stop-charging (13.2) on the way home. */
    if (op == RVC_OP_RUNNING || op == RVC_OP_PAUSED)
      return action(RVC_SIID_CLEANER, 2);
    if (op == RVC_OP_SEEKING_CHARGER)
      return action(RVC_SIID_CHARGE, 2);
    none.stop_pending = true;
    return none;
  }
  if (op == RVC_OP_ERROR)
    return refuse_mode(refusal_of_fault((miot->have & RVC_HAVE_FAULT) ? miot->fault : 0xFF));
  bool working = view->run_mode != RVC_RUN_IDLE &&
                 (op == RVC_OP_RUNNING || op == RVC_OP_PAUSED || op == RVC_OP_SEEKING_CHARGER);
  /* No DirectModeChange: one cleaning mode to another goes through Idle. */
  if (working && mode != view->run_mode)
    return refuse_mode(RVC_MODE_INVALID_IN_MODE);
  if (working && op == RVC_OP_RUNNING)
    return none;
  if (working && op == RVC_OP_PAUSED)
    return action(RVC_SIID_CLEANER, 1);
  rvc_plan_t plan = {0};
  plan.req[0] = (rvc_req_t){RVC_REQ_SET, RVC_SIID_CLEANER, 4, rvc_run_mode_miot(mode)};
  plan.req[1] = (rvc_req_t){RVC_REQ_ACTION, RVC_SIID_CLEANER, 1, 0};
  plan.count = 2;
  return plan;
}

rvc_plan_t rvc_plan_clean_mode(const rvc_view_t *view, uint8_t mode) {
  if (mode >= RVC_CLEAN_COUNT)
    return refuse_mode(RVC_MODE_GENERIC_FAILURE);
  /* No DirectModeChange until a capture shows the MCU takes 2.6 while it sweeps. */
  if (view->op_state == RVC_OP_RUNNING || view->op_state == RVC_OP_PAUSED)
    return refuse_mode(RVC_MODE_CLEANING_IN_PROGRESS);
  rvc_plan_t plan = {0};
  plan.req[0] = (rvc_req_t){RVC_REQ_SET, RVC_SIID_CLEANER, 6, mode};
  plan.count = 1;
  return plan;
}

rvc_plan_t rvc_plan_pause(const rvc_view_t *view) {
  /* The spec has no pause action: stop-sweeping leaves the robot in Paused (2.1 = 3). */
  if (view->op_state == RVC_OP_RUNNING)
    return action(RVC_SIID_CLEANER, 2);
  if (view->op_state == RVC_OP_SEEKING_CHARGER)
    return action(RVC_SIID_CHARGE, 2);
  return refuse_op(RVC_ERR_COMMAND_INVALID_IN_STATE);
}

rvc_plan_t rvc_plan_resume(const rvc_view_t *view) {
  if (view->op_state == RVC_OP_PAUSED)
    return action(RVC_SIID_CLEANER, 1);
  return refuse_op(RVC_ERR_COMMAND_INVALID_IN_STATE);
}

rvc_plan_t rvc_plan_go_home(const rvc_view_t *view) {
  if (view->op_state == RVC_OP_CHARGING || view->op_state == RVC_OP_DOCKED)
    return refuse_op(RVC_ERR_COMMAND_INVALID_IN_STATE);
  /* 13.1, not 2.3: on firmware 2.0.8 only 13.1 sends the robot home. */
  return action(RVC_SIID_CHARGE, 1);
}

rvc_plan_t rvc_plan_identify(void) { return action(RVC_SIID_IDENTIFY, 1); }

/* ---- Battery ---------------------------------------------------------------------------------- */

uint8_t rvc_battery_half_percent(uint8_t percent) {
  return (uint8_t)(percent > 100 ? 200 : percent * 2);
}
uint8_t rvc_battery_charge_level(uint8_t percent) {
  return percent <= 10 ? 2 : percent <= 20 ? 1 : 0;
}
uint8_t rvc_battery_charge_state(const rvc_miot_t *miot) {
  if (!(miot->have & RVC_HAVE_CHARGING))
    return 0;
  switch (miot->charging) {
  case 1: return 1;
  case 2: return 2;
  default: return 3;
  }
}

/* ---- Polling ---------------------------------------------------------------------------------- */

static const rvc_prop_id_t state_batch[] = {{2, 1}, {2, 2}, {3, 1}, {3, 2}, {16, 1}};
static const rvc_prop_id_t settings_batch[] = {{2, 4}, {2, 5}, {2, 6}};

size_t rvc_poll_batch(unsigned pass, const rvc_prop_id_t **ids) {
  /* The settings change only from the app or the robot's buttons: every sixth pass, and first. */
  if (pass % 6 == 0) {
    *ids = settings_batch;
    return sizeof settings_batch / sizeof settings_batch[0];
  }
  *ids = state_batch;
  return sizeof state_batch / sizeof state_batch[0];
}

unsigned rvc_poll_interval_s(const rvc_view_t *view) {
  switch (view->op_state) {
  case RVC_OP_RUNNING:
  case RVC_OP_PAUSED:
  case RVC_OP_SEEKING_CHARGER:
  case RVC_OP_ERROR:
    return 2;
  default:
    return 10;
  }
}
