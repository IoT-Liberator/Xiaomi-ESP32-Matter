#pragma once
#include "autocurve_state.h"
#ifdef __cplusplus
extern "C" {
#endif

/* The policies at boot (autocurve_startup) and the revision they need, unless the boot follows
 * the OTA whose target the one-time key names (`skip_key`, empty or NULL when absent) and that
 * is the image running (`running`). Returns a mask of the switches changed. */
unsigned autocurve_boot_policies(autocurve_state_t *state, const char *skip_key,
                                 const char *running);

#ifdef __cplusplus
}
#endif
