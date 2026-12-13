#pragma once
/* Endpoint 1, the Robotic Vacuum Cleaner (device type 0x0074): RVC Run Mode, RVC Clean Mode,
 * RVC Operational State, Power Source and Identify, fed by robot/main/robot_link.h. */
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

bool matter_rvc_start(void);
/* From the application task, once a second: folds the MCU's latest values into the clusters
 * and queues the next poll when it is due. */
void matter_rvc_tick(void);
#if !RVC_BENCH_J1
bool matter_rvc_commissioned(void);
bool matter_rvc_window_open(void);
#endif
/* The MCU's `restore`: Matter forgets its fabrics and the unit restarts. */
void matter_rvc_factory_reset(void);

#ifdef __cplusplus
}
#endif
