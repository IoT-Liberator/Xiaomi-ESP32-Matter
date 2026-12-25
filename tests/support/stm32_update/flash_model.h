#pragma once
/* The MCU image partition as NOR flash, for host tests of the MCU image store: programming only
 * clears bits, erasing takes whole sectors, and power can fail inside any operation. Stands in
 * for the three raw calls of the storage map. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FLASH_MODEL_BYTES 0x100000u
#define FLASH_MODEL_SECTOR 0x1000u

extern uint8_t flash_model[FLASH_MODEL_BYTES];
extern struct flash_model_counters {
  unsigned reads, writes, erased_sectors, operations;
  /* Power fails inside the operation with this number, counted from 1; 0 = never. Every write
   * call and every erased sector is one operation. After the failure every call fails. */
  unsigned fail_at;
  bool dead;
  uint32_t seed;
} flash_model_state;

void flash_model_fill(uint8_t value);
void flash_model_random(uint32_t seed);
/* Power returns: the flash keeps what the failure left. */
void flash_model_power_on(void);

/* A slot image the stock bootloader would accept: header, vectors, CRC; signed with the key the
 * store trusts (docs/MCU_UPDATE.md, "Who made the image"). */
void flash_model_image(uint8_t *image, uint32_t length, uint8_t marker);

/* Signing as tools/sign-mcu-image.py does: the block in the reserved bytes of the slot header,
 * version 1.2.3 build 4, then the slot CRC again. Two key pairs are drawn at the first use, both
 * P-256: the one whose public key the store trusts (stm32_update_signing_key), and another. */
enum { FLASH_MODEL_TRUSTED_KEY = 0, FLASH_MODEL_OTHER_KEY = 1 };
void flash_model_sign(uint8_t *image, uint32_t length, int key);
void flash_model_sign_version(uint8_t *image, uint32_t length, int key, uint8_t patch); /* 1.2.x */
/* The store trusts this public key from now on (65 bytes, uncompressed point). */
void flash_model_trust(const uint8_t key[65]);
/* The store trusts a new key that nothing has signed with: what a firmware with another key
 * sees. */
void flash_model_trust_new_key(void);
uint32_t flash_model_crc(const uint8_t *data, size_t size);
void flash_model_sha256(const uint8_t *data, size_t size, uint8_t digest[32]);
