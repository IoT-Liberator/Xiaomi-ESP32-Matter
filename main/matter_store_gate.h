#pragma once
/* The gate in front of Matter's NVS partition (main/matter_store_gate.c). It has no interface a
 * writer calls: the linker puts it in front of nvs_flash. What it exports is what it counted. */
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  uint32_t refused;     /* writes answered ESP_ERR_NVS_NOT_ENOUGH_SPACE without touching NVS */
  uint32_t below_floor; /* must-succeed writes that found less room than the rule guarantees */
  uint32_t untracked;   /* handles the table had no slot for: their writes were not weighed */
} matter_store_gate_counters_t;

void matter_store_gate_counters(matter_store_gate_counters_t *out);

#ifdef __cplusplus
}
#endif
