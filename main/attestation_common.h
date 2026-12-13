#pragma once
/* The test attestation chain that every image presents: one device attestation certificate and
 * key for all units. The key is public; the data file states what that means.
 * tools/verify-firmware.py requires these symbols, and the bytes of the key, in the image. */
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

extern const uint8_t attestation_common_dac[];
extern const size_t attestation_common_dac_size;
extern const uint8_t attestation_common_pai[];
extern const size_t attestation_common_pai_size;
extern const uint8_t attestation_common_cd[];
extern const size_t attestation_common_cd_size;
extern const uint8_t attestation_common_dac_public_key[];
extern const size_t attestation_common_dac_public_key_size;
extern const uint8_t attestation_common_dac_private_key[];
extern const size_t attestation_common_dac_private_key_size;

#ifdef __cplusplus
}
#endif
