#pragma once
/* The Mi Robot Vacuum-Mop Essential (mijia.vacuum.v2, MJSTG1) as a Matter Robotic Vacuum Cleaner:
 * the translation between the MCU's MIoT properties and the RVC clusters, with no I/O, so that
 * the host tests can hold every rule (robot/tests/test_rvc_model.c). robot/docs/RVC_MAPPING.md
 * gives the tables and their sources. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* MIoT ids of the published spec urn:miot-spec-v2:device:vacuum:0000A006:mijia-v2:1. */
enum {
  RVC_SIID_CLEANER = 2, /* 2.1 status, 2.2 fault, 2.4 mode, 2.5 water, 2.6 fan; actions 2.1, 2.2 */
  RVC_SIID_BATTERY = 3, /* 3.1 level, 3.2 charging state */
  RVC_SIID_IDENTIFY = 6, /* action 6.1 */
  RVC_SIID_CHARGE = 13, /* actions 13.1 start-charging, 13.2 stop-charging */
  RVC_SIID_OTHER = 16, /* 16.1 mop status */
};

/* What the MCU last said. A `have` bit is set once the property was read or reported. */
typedef struct {
  uint8_t status;   /* 2.1: 1 Idle, 2 Sweeping, 3 Paused, 4 Error, 5 Charging, 6 Go Charging */
  uint8_t fault;    /* 2.2: 0..12 */
  uint8_t mode;     /* 2.4: 1 Auto, 2 Spot, 3 Wallflow (edge) */
  uint8_t water;    /* 2.5: 1..3 */
  uint8_t fan;      /* 2.6: 0 Silence, 1 Standard, 2 Middle, 3 Enhance */
  uint8_t battery;  /* 3.1: 0..100 % */
  uint8_t charging; /* 3.2: 0 not charging, 1 charging, 2 charged */
  bool mop;         /* 16.1: mop module installed */
  uint16_t have;    /* RVC_HAVE_* bits */
  uint32_t status_updated_ms; /* Time of the last MCU observation of 2.1, even if unchanged. */
} rvc_miot_t;

enum {
  RVC_HAVE_STATUS = 1u << 0,
  RVC_HAVE_FAULT = 1u << 1,
  RVC_HAVE_MODE = 1u << 2,
  RVC_HAVE_WATER = 1u << 3,
  RVC_HAVE_FAN = 1u << 4,
  RVC_HAVE_BATTERY = 1u << 5,
  RVC_HAVE_CHARGING = 1u << 6,
  RVC_HAVE_MOP = 1u << 7,
};

/* Takes one MIoT value as the wire spells it. False for a property this map does not own or a
 * value out of the spec's range: the MIIO engine then refuses it (miot_callbacks_t.validate). */
bool rvc_miot_accepts(uint16_t siid, uint16_t piid, const char *value);
bool rvc_miot_apply(rvc_miot_t *miot, uint16_t siid, uint16_t piid, const char *value);

/* RVC Operational State (0x0061) values used here. */
enum {
  RVC_OP_STOPPED = 0x00,
  RVC_OP_RUNNING = 0x01,
  RVC_OP_PAUSED = 0x02,
  RVC_OP_ERROR = 0x03,
  RVC_OP_SEEKING_CHARGER = 0x40,
  RVC_OP_CHARGING = 0x41,
  RVC_OP_DOCKED = 0x42,
};
/* The states the cluster lists (OperationalStateList), in order. */
#define RVC_OP_STATE_COUNT 7
uint8_t rvc_op_state_at(size_t index);

/* ErrorStateEnum values used here. */
enum {
  RVC_ERR_NONE = 0x00,
  RVC_ERR_UNABLE_TO_START_OR_RESUME = 0x01,
  RVC_ERR_UNABLE_TO_COMPLETE = 0x02,
  RVC_ERR_COMMAND_INVALID_IN_STATE = 0x03,
  RVC_ERR_FAILED_TO_FIND_DOCK = 0x40,
  RVC_ERR_STUCK = 0x41,
  RVC_ERR_DUST_BIN_MISSING = 0x42,
  RVC_ERR_WATER_TANK_EMPTY = 0x44,
  RVC_ERR_LOW_BATTERY = 0x48,
  RVC_ERR_WHEELS_JAMMED = 0x4C,
  RVC_ERR_BRUSH_JAMMED = 0x4D,
  RVC_ERR_NAVIGATION_SENSOR_OBSCURED = 0x4E,
};
/* The ErrorStateID of fault 2.2 (0 for NoError, or an unknown fault: UnableToCompleteOperation). */
uint8_t rvc_error_of_fault(uint8_t fault);
/* A short English label of the fault for ErrorStateLabel/ErrorStateDetails, never NULL. */
const char *rvc_fault_label(uint8_t fault);

/* RVC Run Mode (0x0054). Values are the list's indices, registered alphabetically by label:
 * Apple Home shows the list sorted and selects by position. */
enum {
  RVC_RUN_AUTO = 0,  /* Cleaning + Auto: 2.4 = 1 */
  RVC_RUN_EDGE = 1,  /* Cleaning: 2.4 = 3 */
  RVC_RUN_IDLE = 2,  /* Idle */
  RVC_RUN_SPOT = 3,  /* Cleaning: 2.4 = 2 */
  RVC_RUN_COUNT = 4,
};
/* Mode tags (common: Auto 0x0000; RVC Run: Idle 0x4000, Cleaning 0x4001). */
#define RVC_TAG_AUTO 0x0000
#define RVC_TAG_QUIET 0x0002
#define RVC_TAG_MAX 0x0007
#define RVC_TAG_IDLE 0x4000
#define RVC_TAG_CLEANING 0x4001
#define RVC_TAG_VACUUM 0x4001 /* RVC Clean Mode */
#define RVC_TAG_MOP 0x4002    /* RVC Clean Mode */
typedef struct {
  const char *label;
  uint16_t tags[3];
  uint8_t tag_count;
} rvc_mode_info_t;
const rvc_mode_info_t *rvc_run_mode_info(uint8_t mode);
/* The MIoT 2.4 value of a cleaning run mode; 0 for Idle or an unknown mode. */
uint8_t rvc_run_mode_miot(uint8_t mode);

/* RVC Clean Mode (0x0055): the four suction levels of 2.6, values 0..3 as on the wire. The
 * water level (2.5) is not exposed in this first build (robot/docs/RVC_MAPPING.md). */
#define RVC_CLEAN_COUNT 4
const rvc_mode_info_t *rvc_clean_mode_info(uint8_t mode, bool mop);

/* What Matter shows, derived from the MCU's state and from whether a cleaning task (a run the
 * robot has not finished) is open. */
typedef struct {
  uint8_t op_state;
  uint8_t error;     /* ErrorStateID while op_state is RVC_OP_ERROR, otherwise RVC_ERR_NONE */
  uint8_t run_mode;  /* RVC_RUN_* */
  uint8_t clean_mode;
  bool clean_known;
} rvc_view_t;

/* The task tracker: a task opens when the robot sweeps and closes when it rests (charging,
 * docked or stopped). Its close is the RVC OperationCompletion event. */
typedef struct {
  bool active;
  uint8_t run_mode; /* the cleaning run mode of the open task */
  uint32_t started_s, paused_s, pause_began_s;
  bool paused;
  uint8_t reported_fault; /* last raw MIoT cause in Error */
  uint8_t last_error; /* the last ErrorStateID seen while the task was open */
} rvc_task_t;

typedef struct {
  bool completed;       /* emit OperationCompletion */
  uint8_t error;        /* its CompletionErrorCode */
  uint32_t total_s, paused_s;
  bool error_raised;    /* emit OperationalError: entered Error or the cause changed */
} rvc_transition_t;

void rvc_task_init(rvc_task_t *task);
/* Folds the MCU's state into the view and the task; `now_s` is any monotonic seconds count. */
rvc_view_t rvc_view(const rvc_miot_t *miot, rvc_task_t *task, uint8_t previous_op_state,
                    uint32_t now_s, rvc_transition_t *transition);

/* A command as MIoT requests: at most two, sent in order (a SET of 2.4, then an action). */
typedef enum { RVC_REQ_NONE, RVC_REQ_SET, RVC_REQ_ACTION } rvc_req_kind_t;
typedef struct {
  rvc_req_kind_t kind;
  uint16_t siid, id; /* piid for SET, aiid for ACTION */
  uint8_t value;     /* SET only */
} rvc_req_t;
typedef struct {
  rvc_req_t req[2];
  uint8_t count;
  /* ChangeToMode answer: 0 Success, or a ModeBase/RVC status (InvalidInMode 0x03, Stuck 0x41, ...)
   * when nothing is sent. */
  uint8_t mode_status;
  /* OperationalCommandResponse error when nothing is sent (RVC_ERR_*). */
  uint8_t op_error;
  bool stop_pending; /* Stop while the MCU still reports Idle, before a start is visible. */
} rvc_plan_t;

/* ModeBase status codes used here. */
#define RVC_MODE_SUCCESS 0x00
#define RVC_MODE_INVALID_IN_MODE 0x03
#define RVC_MODE_STUCK 0x41
#define RVC_MODE_DUST_BIN_MISSING 0x42
#define RVC_MODE_WATER_TANK_EMPTY 0x44
#define RVC_MODE_BATTERY_LOW 0x48
#define RVC_MODE_CLEANING_IN_PROGRESS 0x40 /* RVC Clean Mode */
#define RVC_MODE_GENERIC_FAILURE 0x02

rvc_plan_t rvc_plan_run_mode(const rvc_miot_t *miot, const rvc_view_t *view, uint8_t mode);
rvc_plan_t rvc_plan_clean_mode(const rvc_view_t *view, uint8_t mode);
rvc_plan_t rvc_plan_pause(const rvc_view_t *view);
rvc_plan_t rvc_plan_resume(const rvc_view_t *view);
rvc_plan_t rvc_plan_go_home(const rvc_view_t *view);
rvc_plan_t rvc_plan_identify(void);

/* Power Source: BatPercentRemaining in half percent, BatChargeLevel (0 OK, 1 Warning, 2 Critical)
 * and BatChargeState (0 Unknown, 1 IsCharging, 2 IsAtFullCharge, 3 IsNotCharging). */
uint8_t rvc_battery_half_percent(uint8_t percent);
uint8_t rvc_battery_charge_level(uint8_t percent);
uint8_t rvc_battery_charge_state(const rvc_miot_t *miot);

/* The MIoT reads of one poll: the state batch every pass, the settings every `settings_every`. */
typedef struct {
  uint16_t siid, piid;
} rvc_prop_id_t;
size_t rvc_poll_batch(unsigned pass, const rvc_prop_id_t **ids);
/* Seconds between polls: short while the robot moves, long at rest. */
unsigned rvc_poll_interval_s(const rvc_view_t *view);

#ifdef __cplusplus
}
#endif
