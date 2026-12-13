#include "service_manager.h"

static bool managed(const service_manager_t *m, unsigned id) { return m->ops[id].start != 0; }

static bool running(const service_manager_t *m, unsigned id) {
  return m->ops[id].running && m->ops[id].running();
}

uint32_t service_manager_apply(service_manager_t *m, uint32_t required, uint32_t now_s) {
  uint32_t result = 0;
  for (unsigned id = 0; id < SERVICE_COUNT; ++id)
    if (managed(m, id) && !(required & SERVICE_BIT(id)) && running(m, id) && m->ops[id].stop)
      m->ops[id].stop();
  for (unsigned id = 0; id < SERVICE_COUNT; ++id) {
    if (!managed(m, id))
      continue;
    if (!(required & SERVICE_BIT(id))) {
      m->failed &= ~SERVICE_BIT(id); /* a later requirement starts at once */
    } else if (!running(m, id) &&
               (!(m->failed & SERVICE_BIT(id)) || (int32_t)(now_s - m->retry_at[id]) >= 0)) {
      if (m->ops[id].start()) {
        m->failed &= ~SERVICE_BIT(id);
      } else {
        m->failed |= SERVICE_BIT(id);
        m->retry_at[id] = now_s + SERVICE_RETRY_S;
      }
    }
    if (running(m, id))
      result |= SERVICE_BIT(id);
  }
  return result;
}
