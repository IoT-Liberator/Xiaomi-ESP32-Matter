#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Normal stock identity integrity, usable with synthetic fixtures on the host. */
uint8_t xiaomi_factory_crc(const uint8_t *data, size_t size);
bool xiaomi_factory_validate(const uint8_t mac[6], const uint8_t block[24], uint8_t crc,
                             uint64_t *did);
#ifdef __cplusplus
}
#endif
