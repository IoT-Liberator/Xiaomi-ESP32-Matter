#include "xiaomi_identity.h"
#include "decimal64.h"
#include "xiaomi_factory.h"
#include <esp_efuse.h>
#include <esp_efuse_table.h>
#include <esp_mac.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/ssl.h>
#include <psa/crypto.h>
#include <string.h>

#if defined(CONFIG_BOOTLOADER_APP_ANTI_ROLLBACK) && CONFIG_BOOTLOADER_APP_ANTI_ROLLBACK
#error "Stock Xiaomi identity occupies BLOCK3; do not burn IDF anti-rollback bits into it"
#endif
static uint64_t factory_did;
static uint8_t factory_mac[6];
static bool read_identity(uint8_t mac[6], uint8_t block[24], uint64_t *did) {
  uint8_t crc = 0;
  return esp_efuse_read_field_blob(ESP_EFUSE_MAC_FACTORY, mac, 48) == ESP_OK &&
         esp_efuse_read_field_blob(ESP_EFUSE_MAC_FACTORY_CRC, &crc, 8) == ESP_OK &&
         esp_efuse_read_block(EFUSE_BLK3, block, 0, 192) == ESP_OK &&
         xiaomi_factory_validate(mac, block, crc, did);
}
bool xiaomi_identity_prepare(void) {
  uint8_t mac[6] = {0}, block[24] = {0};
  uint64_t did = 0;
  bool valid = read_identity(mac, block, &did);
  mbedtls_platform_zeroize(block, sizeof(block));
  /* Xiaomi stores a MAC+DID+PSK CRC, whereas IDF's default getter checks MAC alone.
   * Validate the complete stock record before installing its base MAC. */
  if (!valid || esp_base_mac_addr_set(mac) != ESP_OK)
    return false;
  memcpy(factory_mac, mac, sizeof(mac));
  factory_did = did;
  return true;
}
bool xiaomi_identity_did(uint64_t *did) {
  if (!did || !factory_did)
    return false;
  *did = factory_did;
  return true;
}
bool xiaomi_identity_mac(uint8_t mac[6]) {
  if (!mac || !factory_did)
    return false;
  memcpy(mac, factory_mac, sizeof(factory_mac));
  return true;
}
bool xiaomi_identity_sign(void *unused, const uint8_t transcript[64], uint8_t digest[32]) {
  (void)unused;
  if (!transcript || !digest || !factory_did)
    return false;
  uint8_t mac[6] = {0}, block[24] = {0};
  uint64_t did = 0;
  bool ok = read_identity(mac, block, &did) && did == factory_did &&
            !memcmp(mac, factory_mac, sizeof(mac));
  if (ok) {
    /* HMAC-SHA256 keyed with the factory PSK, a volatile key destroyed at once. */
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_key_id_t id = 0;
    size_t length = 0;
    psa_set_key_type(&attributes, PSA_KEY_TYPE_HMAC);
    psa_set_key_algorithm(&attributes, PSA_ALG_HMAC(PSA_ALG_SHA_256));
    psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_SIGN_MESSAGE);
    ok = psa_crypto_init() == PSA_SUCCESS &&
         psa_import_key(&attributes, block + 8, 16, &id) == PSA_SUCCESS &&
         psa_mac_compute(id, PSA_ALG_HMAC(PSA_ALG_SHA_256), transcript, 64, digest, 32, &length) ==
             PSA_SUCCESS &&
         length == 32;
    psa_destroy_key(id);
  }
  mbedtls_platform_zeroize(block, sizeof(block));
  if (!ok)
    mbedtls_platform_zeroize(digest, 32);
  return ok;
}

bool xiaomi_identity_conf_psk(void *conf) {
  if (!conf || !factory_did)
    return false;
  uint8_t mac[6] = {0}, block[24] = {0};
  uint64_t did = 0;
  char identity[4 + DECIMAL64_SIZE] = "DID=";
  bool ok = read_identity(mac, block, &did) && did == factory_did &&
            !memcmp(mac, factory_mac, sizeof(mac)) &&
            decimal_u64(identity + 4, sizeof(identity) - 4, did) &&
            mbedtls_ssl_conf_psk((mbedtls_ssl_config *)conf, block + 8, 16,
                                 (const unsigned char *)identity, strlen(identity)) == 0;
  mbedtls_platform_zeroize(block, sizeof(block));
  return ok;
}
