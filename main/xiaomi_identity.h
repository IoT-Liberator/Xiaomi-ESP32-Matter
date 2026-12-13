#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Call before any network/radio initialization. Reads eFuse, never writes it.
 * Installs the CRC-validated stock base MAC; keys never leave this module. */
bool xiaomi_identity_prepare(void);
bool xiaomi_identity_did(uint64_t *did);
/* The factory MAC the identity was validated with (the station's base MAC). */
bool xiaomi_identity_mac(uint8_t mac[6]);
bool xiaomi_identity_sign(void *unused, const uint8_t transcript[64], uint8_t digest[32]);
/* Gives an mbedTLS client configuration (mbedtls_ssl_config *) the stock cloud PSK: identity
 * "DID=<decimal DID>", key the 16 factory bytes. mbedTLS keeps its own copy for the life of the
 * configuration; this module's copy is wiped before it returns. False when the identity is
 * absent or no longer matches the one validated at start. */
bool xiaomi_identity_conf_psk(void *conf);
#ifdef __cplusplus
}
#endif
