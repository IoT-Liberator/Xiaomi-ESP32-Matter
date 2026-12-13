#pragma once
/* The unit's Matter factory data: the record the unit draws itself at its first start, and the
 * test attestation chain built into the image (matter_factory.cpp, docs/FACTORY_DATA.md). */
#include "onboarding_payload.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  char qr[ONBOARDING_QR_SIZE];
  char manual[ONBOARDING_MANUAL_SIZE];
  uint16_t discriminator;
  uint8_t fabrics;
} matter_onboarding_t;

/* Makes the storage of the Matter roles usable and checks that the factory data are complete
 * and the attestation key signs. Call once, before the Matter stack is created and before the
 * radio is initialised; on false the stack must not be started. */
bool matter_factory_ready(void);

/* The onboarding payload, for the unit's owner: a secret. False when the record cannot be read.
 * Only after the Matter stack has started. */
bool matter_factory_onboarding(matter_onboarding_t *onboarding);
/* The QR and manual codes and the discriminator only (fabrics stays 0), without the Matter lock:
 * for the Matter task itself. */
bool matter_factory_pairing_codes(matter_onboarding_t *onboarding);

/* The owner's request for a new passcode, discriminator and verifier (docs/FACTORY_DATA.md,
 * "Replacing the record"): marks the record for replacement at the next start, which draws the
 * new values inside its entropy bracket, then closes a commissioning window that is open, so
 * that the old code opens nothing until the restart. Fabrics are not touched. False when
 * nothing was marked; the window is then left as it was. Only after the Matter stack started. */
bool matter_factory_renew(void);

#ifdef __cplusplus
}
#endif
