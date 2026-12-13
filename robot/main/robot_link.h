#pragma once
/* The robot's MCU over MIIO (UART1, 115200 8N1, CR-terminated ASCII, polled with `get_down`):
 * the shared engine of main/miot_uart.c, with the robot's properties (robot/main/rvc_model.h). */
#include "miot_lifecycle.h"
#include "rvc_model.h"

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

bool robot_link_init(void);
bool robot_link_start(void);
/* The MCU's last values of the properties this build reads, from the engine's cache. */
void robot_link_snapshot(rvc_miot_t *out);
/* Queues the reads of one poll pass (rvc_poll_batch). */
bool robot_link_poll(unsigned pass);
/* Called under the CHIP stack lock. Enqueue only the first step, then advance
 * from the periodic tick, never from a UART callback or a blocking wait. */
bool robot_link_send(const rvc_plan_t *plan);
void robot_link_advance(const rvc_miot_t *snapshot);
/* Under the same lock, preserve the selected mode during Start. The
 * operational state and task accounting continue to follow only the MCU. */
uint8_t robot_link_run_mode(const rvc_view_t *view, uint8_t selected);
/* Only an active Xiaomi connection qualifies as cloud. A Matter fabric is local. */
const char *robot_link_network_state(bool connected, bool provisioned);
/* The MCU's network indicator: unprov, offline, local or cloud. */
bool robot_link_set_network(const char *state);
bool robot_link_desynchronized(void);
/* `reboot` or `restore` from the MCU (the robot's buttons), to be carried out by the caller,
 * which then calls robot_link_lifecycle_finished(). */
miot_lifecycle_action_t robot_link_take_lifecycle(void);
void robot_link_lifecycle_finished(void);

#ifdef __cplusplus
}
#endif
