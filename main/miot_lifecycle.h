#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef enum {
  MIOT_LIFE_NONE,
  MIOT_LIFE_COMMISSION,
  MIOT_LIFE_REBOOT,
  MIOT_LIFE_FACTORY_RESET
} miot_lifecycle_action_t;
typedef enum { MIOT_LIFE_RESERVE, MIOT_LIFE_COMMIT, MIOT_LIFE_CANCEL } miot_lifecycle_phase_t;
typedef struct {
  miot_lifecycle_action_t action, last;
  uint32_t due_ms, last_ms;
  bool committed, seen;
} miot_lifecycle_t;
bool miot_lifecycle_reserve(miot_lifecycle_t *state, miot_lifecycle_action_t action, uint32_t now);
void miot_lifecycle_finish(miot_lifecycle_t *state, bool acked);
miot_lifecycle_action_t miot_lifecycle_take(miot_lifecycle_t *state, uint32_t now);
