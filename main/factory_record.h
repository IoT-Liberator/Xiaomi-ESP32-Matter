#pragma once
/* The per-device Matter factory record: nobody provisions a unit by cable, so the unit draws
 * the record itself, once. docs/FACTORY_DATA.md has the reasons.
 *
 * The record is one NVS blob, the seal (namespace chip-factory, key FACTORY_RECORD_KEY, in the
 * partition of STORAGE_FACTORY): passcode, discriminator, PBKDF iteration count, salt, SPAKE2+
 * verifier and the unique id for the rotating device id, with a format version and a CRC. NVS
 * replaces a value as a whole, so after a power cut the seal is absent or complete. Everything
 * the Matter stack reads, it reads through the unmodified factory-data provider of the pinned
 * connectedhomeip, from keys of the same namespace in that provider's own encodings. Those keys
 * are copies: they are derived from the seal, and from the instance description of the image,
 * at every start, and a missing or different copy is rewritten. They never decide anything.
 *
 * The seal holds the passcode: the record is a secret. Nothing here logs. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FACTORY_RECORD_NAMESPACE "chip-factory"
#define FACTORY_RECORD_KEY "3h-record"
/* Used only while the record is replaced (factory_record_request_renewal()): the new seal before
 * it takes the place of the old one, and the request itself, the CRC of the seal it replaces. */
#define FACTORY_RECORD_NEXT_KEY "3h-next"
#define FACTORY_RECORD_RENEW_KEY "3h-renew"
#define FACTORY_RECORD_SALT_BYTES 32     /* the largest salt the specification allows */
#define FACTORY_RECORD_VERIFIER_BYTES 97 /* w0 (32 bytes), then L as an uncompressed point */
#define FACTORY_RECORD_UNIQUE_ID_BYTES 16
/* PBKDF2 iterations of the verifier: the specification's minimum (1000 to 100000). A higher
 * count protects a passcode against whoever obtains the verifier; here the passcode is stored
 * beside it, so the count buys nothing and only lengthens the first start. */
#define FACTORY_RECORD_ITERATIONS 1000u
#define FACTORY_RECORD_SERIAL_SIZE 33 /* Matter allows 32 characters */

typedef struct {
  uint32_t passcode;
  uint16_t discriminator;
  uint32_t iterations;
  uint8_t salt[FACTORY_RECORD_SALT_BYTES];
  uint8_t verifier[FACTORY_RECORD_VERIFIER_BYTES];
  uint8_t unique_id[FACTORY_RECORD_UNIQUE_ID_BYTES];
} factory_record_t;

/* What the image, not the unit's random draw, contributes to the provider's keys. */
typedef struct {
  uint16_t vendor_id;
  uint16_t product_id;
  uint16_t hardware_version;
  const char *vendor_name;
  const char *product_name;
  const char *hardware_version_string;
  const char *serial_number; /* at most FACTORY_RECORD_SERIAL_SIZE - 1 characters */
} factory_instance_t;

typedef enum {
  FACTORY_RECORD_READY,    /* a valid seal existed; the provider's keys agree with it */
  FACTORY_RECORD_CREATED,  /* no seal existed; one was drawn, written and read back */
  FACTORY_RECORD_FOREIGN,  /* the key holds something this image does not understand: kept */
  FACTORY_RECORD_STORAGE,  /* NVS failed, or a value did not read back as written */
  FACTORY_RECORD_ENTROPY,  /* no true random numbers were available: nothing was written */
  FACTORY_RECORD_VERIFIER, /* the verifier could not be computed: nothing was written */
  FACTORY_RECORD_ARGUMENT,
  FACTORY_RECORD_SELF_CHECK, /* the record is in place; the caller's check of the result failed */
} factory_record_status_t;

/* The whole first step of a start, inside one entropy bracket (main/factory_entropy.h):
 * factory_record_ensure(), then `self_check` (may be NULL) when the record is usable. The
 * bracket is held over the check on purpose: the first cryptographic operation of a start seeds
 * the Matter stack's own generator, and that operation is the verifier of a new record or the
 * check. Call it before the radio is initialised. On every result but READY and CREATED the
 * Matter stack must not be started. */
factory_record_status_t factory_record_start(const factory_instance_t *instance,
                                             bool (*self_check)(void));

/* Makes the record exist and the provider's keys agree with it. A seal is drawn only when the
 * key is absent, or when the owner asked for a new record (factory_record_request_renewal()), and
 * only inside an entropy bracket the caller holds; a seal that this image does not understand is
 * never replaced. A renewal ends as CREATED. `record` may be NULL; it is zeroed on failure. */
factory_record_status_t factory_record_ensure(const factory_instance_t *instance,
                                              factory_record_t *record);

/* Reads the seal alone, for the onboarding payload. False when it is absent or not valid. */
bool factory_record_read(factory_record_t *record);

/* The owner's request for a new record (docs/FACTORY_DATA.md, "Replacing the record"): stores the
 * CRC of the seal in force under FACTORY_RECORD_RENEW_KEY and reads it back. Draws nothing: the
 * next start replaces that seal inside its entropy bracket. False when the seal cannot be read or
 * the request was not stored. Any task. */
bool factory_record_request_renewal(void);

/* SPAKE2+ verifier of a passcode, by the Matter stack's own implementation on the unit
 * (main/matter_factory.cpp) and by a reference implementation in the host tests. */
bool factory_record_compute_verifier(uint32_t passcode, const uint8_t *salt, size_t salt_bytes,
                                     uint32_t iterations,
                                     uint8_t verifier[FACTORY_RECORD_VERIFIER_BYTES]);

#ifdef __cplusplus
}
#endif
