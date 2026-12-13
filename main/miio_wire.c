#include "miio_wire.h"
#include <string.h>
#ifdef MIOT_HOST_TEST
#include <openssl/evp.h>
#else
#include <psa/crypto.h>
#endif

static bool digest(const uint8_t *data, size_t size, uint8_t out[16]) {
#ifdef MIOT_HOST_TEST
  unsigned length = 0;
  return EVP_Digest(data, size, out, &length, EVP_md5(), NULL) == 1 && length == 16;
#else
  size_t length = 0;
  return psa_crypto_init() == PSA_SUCCESS &&
         psa_hash_compute(PSA_ALG_MD5, data, size, out, 16, &length) == PSA_SUCCESS && length == 16;
#endif
}
static uint32_t read32(const uint8_t *p) {
  return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static void write32(uint8_t *p, uint32_t v) {
  p[0] = v >> 24;
  p[1] = v >> 16;
  p[2] = v >> 8;
  p[3] = v;
}
static bool crypt(bool encrypt, const uint8_t token[16], const uint8_t *in, size_t size,
                  uint8_t *out) {
  uint8_t key[16], material[32], iv[16];
  if (!digest(token, 16, key))
    return false;
  memcpy(material, key, 16);
  memcpy(material + 16, token, 16);
  if (!digest(material, sizeof(material), iv))
    return false;
#ifdef MIOT_HOST_TEST
  EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
  if (!ctx)
    return false;
  int count = 0, final = 0;
  bool ok = EVP_CipherInit_ex(ctx, EVP_aes_128_cbc(), NULL, key, iv, encrypt) == 1 &&
            EVP_CIPHER_CTX_set_padding(ctx, 0) == 1 &&
            EVP_CipherUpdate(ctx, out, &count, in, (int)size) == 1 &&
            EVP_CipherFinal_ex(ctx, out + count, &final) == 1 && (size_t)(count + final) == size;
  EVP_CIPHER_CTX_free(ctx);
#else
  /* AES-128-CBC without padding: `size` is a whole number of blocks. */
  psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
  psa_key_id_t id = 0;
  psa_cipher_operation_t op = PSA_CIPHER_OPERATION_INIT;
  size_t written = 0, tail = 0;
  psa_set_key_type(&attributes, PSA_KEY_TYPE_AES);
  psa_set_key_bits(&attributes, 128);
  psa_set_key_algorithm(&attributes, PSA_ALG_CBC_NO_PADDING);
  psa_set_key_usage_flags(&attributes, encrypt ? PSA_KEY_USAGE_ENCRYPT : PSA_KEY_USAGE_DECRYPT);
  bool ok = psa_import_key(&attributes, key, 16, &id) == PSA_SUCCESS &&
            (encrypt ? psa_cipher_encrypt_setup(&op, id, PSA_ALG_CBC_NO_PADDING)
                     : psa_cipher_decrypt_setup(&op, id, PSA_ALG_CBC_NO_PADDING)) == PSA_SUCCESS &&
            psa_cipher_set_iv(&op, iv, 16) == PSA_SUCCESS &&
            psa_cipher_update(&op, in, size, out, size, &written) == PSA_SUCCESS &&
            psa_cipher_finish(&op, out + written, size - written, &tail) == PSA_SUCCESS &&
            written + tail == size;
  psa_cipher_abort(&op);
  psa_destroy_key(id);
#endif
  memset(key, 0, sizeof(key));
  memset(material, 0, sizeof(material));
  memset(iv, 0, sizeof(iv));
  return ok;
}
bool miio_hello(const uint8_t *p, size_t n) {
  if (!p || n != 32 || p[0] != 0x21 || p[1] != 0x31 || p[2] != 0 || p[3] != 32)
    return false;
  for (size_t i = 4; i < 32; ++i)
    if (p[i] != 0xff)
      return false;
  return true;
}
void miio_hello_reply(uint8_t p[32], uint64_t did, uint32_t stamp) {
  memset(p, 0, 32);
  p[0] = 0x21;
  p[1] = 0x31;
  p[3] = 32;
  write32(p + 4, (uint32_t)(did >> 32));
  write32(p + 8, (uint32_t)did);
  write32(p + 12, stamp);
  /* Discovery never discloses the LAN token. */
  memset(p + 16, 0xff, 16);
}
size_t miio_encode(const uint8_t token[16], uint64_t did, uint32_t stamp, const char *json,
                   uint8_t p[MIIO_PACKET_MAX]) {
  if (!token || !json || !p)
    return 0;
  size_t n = 0;
  while (n <= MIIO_JSON_MAX && json[n])
    ++n;
  if (!n || n > MIIO_JSON_MAX)
    return 0;
  /* JSON's optional trailing NUL is omitted; PKCS#7 frames the exact UTF-8 bytes. */
  size_t padded = (n / 16 + 1) * 16;
  uint8_t plaintext[MIIO_JSON_MAX + 1];
  memcpy(plaintext, json, n);
  memset(plaintext + n, (int)(padded - n), padded - n);
  miio_hello_reply(p, did, stamp);
  p[2] = (uint8_t)((32 + padded) >> 8);
  p[3] = (uint8_t)(32 + padded);
  if (!crypt(true, token, plaintext, padded, p + 32))
    return 0;
  memcpy(p + 16, token, 16);
  uint8_t mic[16];
  if (!digest(p, padded + 32, mic))
    return 0;
  memcpy(p + 16, mic, 16);
  return padded + 32;
}
bool miio_decode(const uint8_t token[16], uint64_t did, const uint8_t *p, size_t n, uint32_t *stamp,
                 char json[MIIO_JSON_MAX + 1]) {
  if (!p || !token || !stamp || !json || n < 48 || n > MIIO_PACKET_MAX || (n - 32) % 16 ||
      p[0] != 0x21 || p[1] != 0x31 || ((size_t)p[2] << 8 | p[3]) != n ||
      read32(p + 4) != (uint32_t)(did >> 32) || read32(p + 8) != (uint32_t)did)
    return false;
  uint8_t copy[MIIO_PACKET_MAX], mic[16];
  memcpy(copy, p, n);
  memcpy(copy + 16, token, 16);
  if (!digest(copy, n, mic))
    return false;
  unsigned difference = 0;
  for (unsigned i = 0; i < 16; ++i)
    difference |= mic[i] ^ p[16 + i];
  if (difference || !crypt(false, token, p + 32, n - 32, copy))
    return false;
  size_t plain = n - 32, padding = copy[plain - 1];
  if (!padding || padding > 16)
    return false;
  for (size_t i = 0; i < padding; ++i)
    if (copy[plain - 1 - i] != padding)
      return false;
  plain -= padding;
  if (plain && copy[plain - 1] == 0)
    --plain;
  if (!plain || plain > MIIO_JSON_MAX || memchr(copy, 0, plain))
    return false;
  memcpy(json, copy, plain);
  json[plain] = 0;
  *stamp = read32(p + 12);
  return true;
}
