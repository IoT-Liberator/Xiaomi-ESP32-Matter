#pragma once
#include "purifier_sample.h"
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Matter 0 = Off; Xiaomi favorite 0 = minimum running level. */
bool matter_bridge_speed(uint8_t speed);
bool matter_bridge_percent(uint8_t percent);
uint8_t matter_bridge_percent_to_speed(uint8_t percent);
uint8_t matter_bridge_speed_to_percent(uint8_t speed);
void matter_bridge_snapshot(purifier_snapshot_t *out);
bool matter_runtime_start(void);
/* Called by application task; snapshots UART then schedules bounded CHIP work. */
void matter_runtime_poll(void);
#ifdef __cplusplus
}
#endif
