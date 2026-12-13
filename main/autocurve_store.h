#pragma once
/* The Auto curve state in NVS (docs/AUTO_CURVE.md): namespace `autocurve` in the `nvs` partition,
 * two records `state_a` and `state_b`. A write goes to the older record with the next generation,
 * so a power cut leaves the old state or the new one, whole. */
#include "autocurve_state.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  AUTOCURVE_STORE_OK = 0,
  /* ESP_ERR_NVS_NOT_ENOUGH_SPACE: nothing was written and the state is unchanged. */
  AUTOCURVE_STORE_NO_SPACE,
  /* Any other NVS error: unknown whether it reached the flash. The store is degraded from now
   * until the next boot and refuses every later write. */
  AUTOCURVE_STORE_FAULT,
  /* The store was already degraded: nothing was tried. */
  AUTOCURVE_STORE_DEGRADED,
} autocurve_store_result_t;

typedef struct {
  bool valid[2];
  autocurve_record_t record[2];
  bool degraded;
} autocurve_store_t;

/* Reads both records and gives the newer valid one, or the defaults when there is none (an
 * absent namespace included). False for any other error opening or reading the namespace: the
 * caller starts in safe mode and does not use or write the state. */
bool autocurve_store_load(autocurve_store_t *store, autocurve_state_t *state);
/* Writes the state as the next generation, into the older record. */
autocurve_store_result_t autocurve_store_commit(autocurve_store_t *store,
                                                const autocurve_state_t *state);
/* Factory reset: the default record (empty slots, null policies) is written as the next
 * generation. Both records are read again first, so it works in safe mode, where the state was
 * not loaded. Anything but AUTOCURVE_STORE_OK means the state is not erased and the caller
 * refuses the reset; a degraded store refuses without trying. */
autocurve_store_result_t autocurve_store_reset(autocurve_store_t *store);

/* The one-time key `su_skip`: the version of the image an OTA is about to boot, so that its
 * first boot does not apply the StartUpOnOff policies. Written before the boot partition changes;
 * refused when the store is degraded. A failure leaves the OTA going and the store as it was. */
#define AUTOCURVE_SKIP_MAX 32u
bool autocurve_store_skip_write(const autocurve_store_t *store, const char *version);
/* Reads the key into `version` (empty when absent) and erases it. False when it cannot be read;
 * `version` is empty then. */
bool autocurve_store_skip_take(char version[AUTOCURVE_SKIP_MAX]);

#ifdef __cplusplus
}
#endif
