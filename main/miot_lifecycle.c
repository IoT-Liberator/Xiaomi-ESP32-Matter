#include "miot_lifecycle.h"
bool miot_lifecycle_reserve(miot_lifecycle_t *s, miot_lifecycle_action_t action, uint32_t now) {
  /* One action in 30 s. A pairing request does not hold back a factory reset: at the panel both
   * are holds of the same keys, and the MCU has already set its own defaults when it asks. */
  bool too_soon = s->seen && now - s->last_ms < 30000u &&
                  !(action == MIOT_LIFE_FACTORY_RESET && s->last == MIOT_LIFE_COMMISSION);
  if (action < MIOT_LIFE_COMMISSION || action > MIOT_LIFE_FACTORY_RESET || s->action || too_soon)
    return false;
  s->action = s->last = action;
  s->last_ms = now;
  s->seen = true;
  s->committed = false;
  s->due_ms = now + (action == MIOT_LIFE_COMMISSION ? 250u : 4000u);
  return true;
}
void miot_lifecycle_finish(miot_lifecycle_t *s, bool acked) {
  if (acked)
    s->committed = true;
  else {
    s->action = MIOT_LIFE_NONE;
    s->committed = false;
  }
}
miot_lifecycle_action_t miot_lifecycle_take(miot_lifecycle_t *s, uint32_t now) {
  if (!s->committed || !s->action || (int32_t)(now - s->due_ms) < 0)
    return MIOT_LIFE_NONE;
  miot_lifecycle_action_t action = s->action;
  s->action = MIOT_LIFE_NONE;
  s->committed = false;
  return action;
}
