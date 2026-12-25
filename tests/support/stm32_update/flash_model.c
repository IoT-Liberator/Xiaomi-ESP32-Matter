#include "flash_model.h"
#include "stm32_update_store.h"
#include "storage_map.h"
#include <assert.h>
#include <openssl/core_names.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <string.h>

uint8_t flash_model[FLASH_MODEL_BYTES];
struct flash_model_counters flash_model_state;
#define state flash_model_state

static uint32_t next(void) {
  state.seed = state.seed * 1664525u + 1013904223u;
  return state.seed >> 8;
}
void flash_model_fill(uint8_t value) { memset(flash_model, value, sizeof(flash_model)); }
void flash_model_random(uint32_t seed) {
  state.seed = seed;
  for (size_t i = 0; i < sizeof(flash_model); ++i)
    flash_model[i] = (uint8_t)next();
}
/* The store's key, which the host build leaves to the test (stm32_update_store.h). */
uint8_t stm32_update_signing_key[STM32_UPDATE_KEY_BYTES];
static EVP_PKEY *keys[2];
static void public_point(EVP_PKEY *key, uint8_t out[65]) {
  size_t length = 0;
  assert(EVP_PKEY_get_octet_string_param(key, OSSL_PKEY_PARAM_PUB_KEY, out, 65, &length) == 1 &&
         length == 65 && out[0] == 4);
}
static void ensure_keys(void) {
  if (keys[0])
    return;
  for (int i = 0; i < 2; ++i)
    assert((keys[i] = EVP_PKEY_Q_keygen(NULL, NULL, "EC", "P-256")));
  public_point(keys[0], stm32_update_signing_key);
}
void flash_model_trust(const uint8_t key[65]) {
  ensure_keys();
  memcpy(stm32_update_signing_key, key, 65);
}
void flash_model_trust_new_key(void) {
  EVP_PKEY *key = EVP_PKEY_Q_keygen(NULL, NULL, "EC", "P-256");
  assert(key);
  ensure_keys();
  public_point(key, stm32_update_signing_key);
  EVP_PKEY_free(key);
}

void flash_model_power_on(void) {
  ensure_keys();
  state.dead = false;
  state.fail_at = 0;
  state.operations = 0;
}
static bool inside(uint32_t offset, size_t size) {
  return offset <= FLASH_MODEL_BYTES && size <= FLASH_MODEL_BYTES - offset;
}
static bool failing(void) { return state.fail_at && ++state.operations == state.fail_at; }

int storage_map_mcu_images_read(uint32_t offset, void *data, size_t size) {
  if (state.dead || !inside(offset, size))
    return 1;
  ++state.reads;
  memcpy(data, flash_model + offset, size);
  return 0;
}
int storage_map_mcu_images_write(uint32_t offset, const void *data, size_t size) {
  const uint8_t *bytes = data;
  if (state.dead || !inside(offset, size))
    return 1;
  ++state.writes;
  size_t done = size;
  if (failing()) {
    state.dead = true;
    done = next() % (size + 1);
  }
  for (size_t i = 0; i < done; ++i) {
    /* The store never programs a cell that is not erased to a value it cannot take. */
    assert((flash_model[offset + i] & bytes[i]) == bytes[i]);
    flash_model[offset + i] = bytes[i];
  }
  if (state.dead && done < size) /* the byte in flight: some of its bits */
    flash_model[offset + done] &= (uint8_t)(bytes[done] | next());
  return state.dead;
}
int storage_map_mcu_images_erase(uint32_t offset, size_t size) {
  if (state.dead || !inside(offset, size) || offset % FLASH_MODEL_SECTOR ||
      size % FLASH_MODEL_SECTOR)
    return 1;
  for (uint32_t sector = offset; sector < offset + size; sector += FLASH_MODEL_SECTOR) {
    if (failing()) {
      /* A torn erase: every cell keeps its value, is erased, or is anything between. */
      state.dead = true;
      unsigned mode = next() % 3;
      for (size_t i = 0; i < FLASH_MODEL_SECTOR; ++i)
        if (mode == 1 || (mode == 2 && (next() & 1)))
          flash_model[sector + i] |= (uint8_t)next();
      if (mode == 1)
        for (size_t i = next() % FLASH_MODEL_SECTOR; i < FLASH_MODEL_SECTOR; ++i)
          flash_model[sector + i] = 0xFF;
      return 1;
    }
    ++state.erased_sectors;
    memset(flash_model + sector, 0xFF, FLASH_MODEL_SECTOR);
  }
  return 0;
}

/* Table-driven, unlike the store's: an independent implementation of the same definition. */
uint32_t flash_model_crc(const uint8_t *data, size_t size) {
  static uint32_t table[256];
  if (!table[1])
    for (uint32_t byte = 0; byte < 256; ++byte) {
      uint32_t value = byte;
      for (int bit = 0; bit < 8; ++bit)
        value = (value >> 1) ^ ((value & 1) ? 0xEDB88320u : 0);
      table[byte] = value;
    }
  uint32_t crc = 0;
  for (size_t i = 0; i < size; ++i)
    crc = (crc >> 8) ^ table[(crc ^ data[i]) & 0xFF];
  return crc;
}
static void put(uint8_t *bytes, uint32_t value) {
  for (int i = 0; i < 4; ++i)
    bytes[i] = (uint8_t)(value >> (8 * i));
}
void flash_model_image(uint8_t *image, uint32_t length, uint8_t marker) {
  for (uint32_t i = 0; i < length; ++i)
    image[i] = (uint8_t)(marker + i * 7u + (i >> 8));
  memset(image + 8, 0xFF, 0x1F8);
  put(image + 0x200, 0x20020000u);
  put(image + 0x204, 0x0800C209u);
  put(image + 4, length);
  flash_model_sign(image, length, FLASH_MODEL_TRUSTED_KEY);
}
void flash_model_sign(uint8_t *image, uint32_t length, int key) {
  flash_model_sign_version(image, length, key, 3);
}
void flash_model_sign_version(uint8_t *image, uint32_t length, int key, uint8_t patch) {
  uint8_t *block = image + STM32_UPDATE_SIGNED_OFFSET, point[65], hash[32], der[80];
  const unsigned char *cursor = der;
  const BIGNUM *r, *s;
  size_t der_length = sizeof(der);
  ensure_keys();
  public_point(keys[key], point);
  memset(block, 0, STM32_UPDATE_SIGNED_BYTES);
  memset(image + STM32_UPDATE_SIGNED_OFFSET + STM32_UPDATE_SIGNED_BYTES, 0xFF,
         0x200 - STM32_UPDATE_SIGNED_OFFSET - STM32_UPDATE_SIGNED_BYTES);
  put(block, 0x4749534Du);                        /* "MSIG" */
  block[4] = 1;                                   /* format */
  block[6] = STM32_UPDATE_SIGNED_KIND;            /* the product */
  block[7] = 1;                                   /* ECDSA P-256 */
  block[8] = 1, block[10] = 2, block[12] = patch; /* 1.2.x */
  put(block + 0x10, 4);                           /* build */
  put(block + 0x14, length);
  flash_model_sha256(point, sizeof(point), hash);
  memcpy(block + 0x18, hash, 8);
  flash_model_sha256(image + 0x200, length - 0x200, block + 0x20);
  flash_model_sha256(block, STM32_UPDATE_SIGNED_MESSAGE, hash);
  EVP_PKEY_CTX *context = EVP_PKEY_CTX_new(keys[key], NULL);
  assert(context && EVP_PKEY_sign_init(context) == 1 &&
         EVP_PKEY_CTX_set_signature_md(context, EVP_sha256()) == 1 &&
         EVP_PKEY_sign(context, der, &der_length, hash, 32) == 1);
  EVP_PKEY_CTX_free(context);
  ECDSA_SIG *sig = d2i_ECDSA_SIG(NULL, &cursor, (long)der_length);
  assert(sig);
  ECDSA_SIG_get0(sig, &r, &s);
  assert(BN_bn2binpad(r, block + 0x40, 32) == 32 && BN_bn2binpad(s, block + 0x60, 32) == 32);
  ECDSA_SIG_free(sig);
  put(image, flash_model_crc(image + 8, length - 8));
}
void flash_model_sha256(const uint8_t *data, size_t size, uint8_t digest[32]) {
  unsigned length = 0;
  assert(EVP_Digest(data, size, digest, &length, EVP_sha256(), NULL) == 1 && length == 32);
}
