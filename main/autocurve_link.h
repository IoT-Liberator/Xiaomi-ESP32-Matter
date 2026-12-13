#pragma once
/* The curve sets and the context switch on the MIIO link (docs/AUTO_CURVE.md, "On the link";
 * docs/MIIO_EXTENSIONS.md section 5). Joins the pure modules autocurve_sync and autocurve_switch
 * to service 91: their requests go out as writes of 91:31-91:33 and reads of 91:30, their results
 * and the MCU's curve state come back here.
 *
 * Every function runs under the port lock (mcu_port_lock); the Matter side takes it around its
 * changes of the persistent state. No clock and no FreeRTOS of its own. */
#include "autocurve_start.h"
#include "autocurve_switch.h"

/* How often the curve state is read while the MCU can run the curve (section 5: at least every
 * 10 s while a curve is active). */
#define AUTOCURVE_LINK_READ_MS 10000u

#ifdef __cplusplus
extern "C" {
#endif

/* Writes the persistent state as it is now; false when it could not. */
typedef bool (*autocurve_link_commit_t)(void);

/* The persistent state is the caller's and stays valid. Before this, nothing of the curve runs. */
void autocurve_link_init(autocurve_state_t *state, autocurve_link_commit_t commit);
/* The Matter group EP6-EP12 started: the sets may be loaded. */
void autocurve_link_group_started(void);
/* One turn, each time the port runs: the MCU's state of service 91, the results and the curve state
 * it reported, then what the modules send. */
void autocurve_link_poll(uint32_t now);
/* The external Auto is active (purifier automation). */
void autocurve_link_external(bool active);
/* The state changed by a profile, Custom value or policy edit: new revisions go out, and an
 * unsent switch is dropped. */
void autocurve_link_edit(void);
/* A Matter command (scenes and OnWithTimedOff included) or the program changed a switch.
 * `before` holds the switches before the change; the state already holds the new ones. */
void autocurve_link_switch_changed(bool away_before, bool night_before, uint32_t now);
/* A user intent on power or mode (EP1, MIIO, external Auto, a program action): an unsent switch
 * is dropped. */
void autocurve_link_intent(void);
/* The 25 s silence asked for the MCU to be probed again; true once. */
bool autocurve_link_take_reset(void);
autocurve_host_t autocurve_link_host(void);
/* A write of FanMode = Auto on EP1 (docs/AUTO_CURVE.md, "FanMode Auto"). `other_pending`: another
 * power or mode mutation of the user is not yet read back. For SET_AUTO the caller sends Auto
 * itself; a START goes out on its own once its set is confirmed. */
autocurve_fan_t autocurve_link_fan_auto(bool other_pending);
/* An admitted start is not yet read back: power and mode mutations on EP1 get Busy. */
bool autocurve_link_start_busy(void);
/* S3: Sleep is published as FanMode Auto. */
bool autocurve_link_sleep_is_auto(void);
/* `mode` (as MIIO 2:5 numbers it) came from a context switch, or one is in flight: not a manual
 * change. */
bool autocurve_link_context_mode(uint8_t mode);
/* The power and mode action of a schedule rule (docs/AUTO_CURVE.md, "Program actions"): in S2 and
 * S3 one write of 91:33 (SetIfGen) with the generation of the last curve state, never retried; it
 * is an intent. The caller does not call this at or after the rule's minute. -1: not S2 or S3, the
 * caller sends it as before; 0: not queued. */
int autocurve_link_program(bool on, uint8_t mode);
/* The MCU's 60 s PM2.5 mean in tenths for EP2's AverageMeasuredValue: false without a curve state
 * of this arming from the last 25 s that carries one. */
bool autocurve_link_pm_average(uint32_t now, uint16_t *avg_x10);
/* The EP1 attributes 36-39 now. `durable_fault`: the store is degraded. */
autocurve_attrs_t autocurve_link_attrs(uint32_t now, bool durable_fault);

#ifdef __cplusplus
}
#endif
