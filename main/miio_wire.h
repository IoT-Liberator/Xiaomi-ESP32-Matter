#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define MIIO_JSON_MAX 2047
#define MIIO_PACKET_MAX 2080
#ifdef __cplusplus
extern "C" {
#endif
/* Wire codec only; caller owns authorization freshness and request deduplication. */
bool miio_hello(const uint8_t *packet, size_t length);
void miio_hello_reply(uint8_t reply[32], uint64_t did, uint32_t stamp);
size_t miio_encode(const uint8_t token[16], uint64_t did, uint32_t stamp, const char *json,
                   uint8_t packet[MIIO_PACKET_MAX]);
bool miio_decode(const uint8_t token[16], uint64_t did, const uint8_t *packet, size_t length,
                 uint32_t *stamp, char json[MIIO_JSON_MAX + 1]);

#ifdef __cplusplus
}
#endif
