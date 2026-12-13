#pragma once
/* Matter onboarding payload: the QR code text ("MT:" and the base-38 form of the 88-bit packed
 * payload) and the manual pairing code (decimal, with a Verhoeff check digit), as the Matter
 * specification defines them and as the pinned connectedhomeip encodes them
 * (src/setup_payload). Total functions over their inputs, no allocation, no stack dependency;
 * tests/onboarding_payload_test.c checks them against that implementation's own vectors. */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ONBOARDING_PASSCODE_MAX 99999998u
#define ONBOARDING_DISCRIMINATOR_MAX 4095u
#define ONBOARDING_QR_SIZE 23     /* "MT:", 19 characters, terminator */
#define ONBOARDING_MANUAL_SIZE 22 /* 11 or 21 digits, terminator */

/* Discovery capabilities bitmask of the QR code. */
#define ONBOARDING_DISCOVERY_SOFT_AP 0x01u
#define ONBOARDING_DISCOVERY_BLE 0x02u
#define ONBOARDING_DISCOVERY_ON_NETWORK 0x04u

typedef struct {
  uint16_t vendor_id;
  uint16_t product_id;
  uint8_t flow;      /* 0 standard, 1 user-intent, 2 custom */
  uint8_t discovery; /* ONBOARDING_DISCOVERY_* */
  uint16_t discriminator;
  uint32_t passcode;
} onboarding_fields_t;

/* 1 to 99999998, without the values the specification excludes (all digits equal, 12345678,
 * 87654321). */
bool onboarding_passcode_valid(uint32_t passcode);

/* Both fail, leaving an empty string, on a field out of range or an excluded passcode. The
 * manual code has 11 digits for the standard flow and 21, with vendor and product id, otherwise.
 */
bool onboarding_qr(const onboarding_fields_t *fields, char out[ONBOARDING_QR_SIZE]);
bool onboarding_manual(const onboarding_fields_t *fields, char out[ONBOARDING_MANUAL_SIZE]);

/* Verhoeff check digit of a string of decimal digits; 0 when the string holds anything else. */
char onboarding_check_digit(const char *digits);

#ifdef __cplusplus
}
#endif
