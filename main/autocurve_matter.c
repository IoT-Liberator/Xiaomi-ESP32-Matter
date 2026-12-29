#include "autocurve_matter.h"
#include <string.h>

unsigned autocurve_boot_policies(autocurve_state_t *state, const char *skip_key,
                                 const char *running) {
  if (skip_key && skip_key[0] && running && !strcmp(skip_key, running))
    return 0;
  unsigned changed = autocurve_startup(state);
  if (changed)
    autocurve_revise(state, false);
  return changed;
}
