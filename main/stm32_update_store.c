/* The MCU image store (stm32_update_store.h). Its flash is the MCU image partition of the storage
 * map, reached through the map's three raw calls and through nothing else. */
#include "stm32_update_store.h"
#include "storage_map.h"
#include <string.h>

#ifdef MIOT_HOST_TEST
#include <openssl/core_names.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/param_build.h>
typedef stm32_update_sha_t sha_t;
static bool sha_begin(sha_t *sha) {
  *sha = EVP_MD_CTX_new();
  return *sha && EVP_DigestInit_ex(*sha, EVP_sha256(), NULL) == 1;
}
static bool sha_add(sha_t *sha, const uint8_t *data, size_t size) {
  return EVP_DigestUpdate(*sha, data, size) == 1;
}
/* Always releases the context; `digest` is written only when `ok`. */
static bool sha_end(sha_t *sha, bool ok, uint8_t digest[32]) {
  ok = ok && EVP_DigestFinal_ex(*sha, digest, NULL) == 1;
  EVP_MD_CTX_free(*sha);
  return ok;
}
/* ECDSA over P-256: `signature` is r and s, big-endian, of the digest `hash`. */
static bool ecdsa_ok(const uint8_t key[STM32_UPDATE_KEY_BYTES], const uint8_t hash[32],
                     const uint8_t signature[64]) {
  OSSL_PARAM_BLD *build = OSSL_PARAM_BLD_new();
  OSSL_PARAM *params = NULL;
  EVP_PKEY_CTX *context = EVP_PKEY_CTX_new_from_name(NULL, "EC", NULL);
  EVP_PKEY *pkey = NULL;
  ECDSA_SIG *sig = ECDSA_SIG_new();
  BIGNUM *r = BN_bin2bn(signature, 32, NULL), *s = BN_bin2bn(signature + 32, 32, NULL);
  unsigned char *der = NULL;
  int der_length = 0;
  bool ok = false;
  if (build && context && sig && r && s &&
      OSSL_PARAM_BLD_push_utf8_string(build, OSSL_PKEY_PARAM_GROUP_NAME, "prime256v1", 0) &&
      OSSL_PARAM_BLD_push_octet_string(build, OSSL_PKEY_PARAM_PUB_KEY, key,
                                       STM32_UPDATE_KEY_BYTES) &&
      (params = OSSL_PARAM_BLD_to_param(build)) && EVP_PKEY_fromdata_init(context) == 1 &&
      EVP_PKEY_fromdata(context, &pkey, EVP_PKEY_PUBLIC_KEY, params) == 1 &&
      ECDSA_SIG_set0(sig, r, s) == 1) {
    r = s = NULL; /* owned by sig now */
    der_length = i2d_ECDSA_SIG(sig, &der);
    EVP_PKEY_CTX *verify = der_length > 0 ? EVP_PKEY_CTX_new(pkey, NULL) : NULL;
    ok = verify && EVP_PKEY_verify_init(verify) == 1 &&
         EVP_PKEY_CTX_set_signature_md(verify, EVP_sha256()) == 1 &&
         EVP_PKEY_verify(verify, der, (size_t)der_length, hash, 32) == 1;
    EVP_PKEY_CTX_free(verify);
  }
  OPENSSL_free(der);
  BN_free(r);
  BN_free(s);
  ECDSA_SIG_free(sig);
  EVP_PKEY_free(pkey);
  EVP_PKEY_CTX_free(context);
  OSSL_PARAM_free(params);
  OSSL_PARAM_BLD_free(build);
  return ok;
}
#else
typedef stm32_update_sha_t sha_t;
static bool sha_begin(sha_t *sha) {
  *sha = psa_hash_operation_init();
  return psa_crypto_init() == PSA_SUCCESS && psa_hash_setup(sha, PSA_ALG_SHA_256) == PSA_SUCCESS;
}
static bool sha_add(sha_t *sha, const uint8_t *data, size_t size) {
  return psa_hash_update(sha, data, size) == PSA_SUCCESS;
}
static bool sha_end(sha_t *sha, bool ok, uint8_t digest[32]) {
  size_t length = 0;
  ok = ok && psa_hash_finish(sha, digest, 32, &length) == PSA_SUCCESS && length == 32;
  psa_hash_abort(sha);
  return ok;
}
/* The verification the application's own signed updates use (ECDSA, P-256), from the PSA
 * crypto that the image links for them and for Matter: no code of its own. The import checks
 * that the key is a point of the curve; the signature is r and s, 32 bytes each. */
static bool ecdsa_ok(const uint8_t key[STM32_UPDATE_KEY_BYTES], const uint8_t hash[32],
                     const uint8_t signature[64]) {
  psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
  psa_key_id_t id = 0;
  psa_set_key_type(&attributes, PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_R1));
  psa_set_key_bits(&attributes, 256);
  psa_set_key_algorithm(&attributes, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
  psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_VERIFY_HASH);
  bool ok =
      psa_crypto_init() == PSA_SUCCESS &&
      psa_import_key(&attributes, key, STM32_UPDATE_KEY_BYTES, &id) == PSA_SUCCESS &&
      psa_verify_hash(id, PSA_ALG_ECDSA(PSA_ALG_SHA_256), hash, 32, signature, 64) == PSA_SUCCESS;
  psa_destroy_key(id);
  return ok;
}
#endif

#define SECTOR STORAGE_SECTOR_BYTES
#define LABEL_MAGIC 0x5355434Du  /* "MCUS" */
#define HEADER_MAGIC 0x4955434Du /* "MCUI" */
#define COMMITTED 0x54494D43u    /* "CMIT"; erased flash until the slot is complete */

/* Both are stored as the processor has them: little-endian, without padding. */
typedef struct {
  uint32_t magic, format;
} label_t;
typedef struct {
  uint32_t magic;
  uint16_t format;
  uint8_t kind, zero;
  uint32_t length;
  uint8_t sha256[32];
  uint32_t crc; /* of the 44 bytes before it */
  uint32_t commit;
} header_t;
_Static_assert(sizeof(label_t) == 8 && sizeof(header_t) == 52, "on-flash layout");
#define HEADER_SEALED offsetof(header_t, commit)

/* Slots follow one another inside the partition. */
#define FITS(model)                                                                                \
  (STM32_UPDATE_##model##_STOCK_OFFSET ==                                                          \
       STM32_UPDATE_APP_OFFSET + SECTOR + STM32_UPDATE_##model##_IMAGE_MAX &&                      \
   STM32_UPDATE_##model##_EEPROM_OFFSET ==                                                         \
       STM32_UPDATE_##model##_STOCK_OFFSET + SECTOR + STM32_UPDATE_##model##_IMAGE_MAX &&          \
   STM32_UPDATE_##model##_STORE_END ==                                                             \
       STM32_UPDATE_##model##_EEPROM_OFFSET + SECTOR + STM32_UPDATE_EEPROM_BYTES &&                \
   STM32_UPDATE_##model##_STORE_END + SECTOR <= STORAGE_MCU_IMAGES_BYTES)
_Static_assert(STM32_UPDATE_APP_OFFSET == SECTOR && FITS(3H) && FITS(4PRO) && FITS(ZA1),
               "store layout");

typedef struct {
  uint32_t header, minimum, maximum;
  bool image;
} slot_t;

static bool slot_of(stm32_update_kind_t kind, slot_t *slot) {
  *slot = (slot_t){STM32_UPDATE_APP_OFFSET, STM32_UPDATE_IMAGE_MIN, STM32_UPDATE_IMAGE_MAX, true};
  if (kind == STM32_UPDATE_STOCK)
    slot->header = STM32_UPDATE_STOCK_OFFSET;
  else if (kind == STM32_UPDATE_EEPROM)
    *slot = (slot_t){STM32_UPDATE_EEPROM_OFFSET, STM32_UPDATE_EEPROM_BYTES,
                     STM32_UPDATE_EEPROM_BYTES, false};
  else if (kind != STM32_UPDATE_APP)
    return false;
  return true;
}

uint32_t stm32_update_crc(uint32_t crc, const uint8_t *data, size_t size) {
  while (size--) {
    crc ^= *data++;
    for (unsigned bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return crc;
}

static uint32_t word(const uint8_t *bytes) {
  return bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

/* 4, 4 Pro and Smartmi */
#define APP_BYTES (0x200u + STM32_UPDATE_RAW_BYTES)
_Static_assert(0x200u + 227330u <= STM32_UPDATE_4PRO_IMAGE_MAX &&
                   0x200u + 236695u <= STM32_UPDATE_ZA1_IMAGE_MAX &&
                   0x200u + STM32_UPDATE_ELITE_MAX <= STM32_UPDATE_ZA1_IMAGE_MAX,
               "a signed image fits its slot");
static bool vectors_ok(const uint8_t *vectors, uint32_t ram_end, uint32_t first, uint32_t end) {
  uint32_t stack = word(vectors), reset = word(vectors + 4);
  return !(stack & 3u) && stack > 0x20000000u && stack <= ram_end && (reset & 1u) &&
         reset >= first && reset < end;
}
static bool raw_vectors_ok(const uint8_t *vectors) {
  return vectors_ok(vectors, STM32_UPDATE_RAW_RAM_END, STM32_UPDATE_RAW_BASE + 8u,
                    STM32_UPDATE_RAW_BASE + STM32_UPDATE_RAW_CODE);
}
static bool elite_head(const uint8_t *file, uint32_t length) {
  return length > STM32_UPDATE_IMAGE_MIN && length <= STM32_UPDATE_ELITE_MAX &&
         word(file + 4) == length - STM32_UPDATE_ELITE_FRAME &&
         vectors_ok(file + 8, 0x20040000u, 0x08008008u,
                    0x08008000u + length - STM32_UPDATE_ELITE_FRAME);
}
bool stm32_update_image_head(const uint8_t *head, uint32_t length) {
  if (PURIFIER_MEB1 && elite_head(head, length))
    return true;
  if (PURIFIER_RAW_LOADER && length == STM32_UPDATE_RAW_BYTES)
    return raw_vectors_ok(head);
  if (word(head + 4) != length || word(head) == 0)
    return false;
  if (PURIFIER_RAW_LOADER)
    return length == APP_BYTES && raw_vectors_ok(head + 0x200);
  if (PURIFIER_MEB1)
    return length > 0x200u && elite_head(head + 0x200, length - 0x200u);
  return length >= STM32_UPDATE_IMAGE_MIN && length <= STM32_UPDATE_IMAGE_MAX &&
         vectors_ok(head + 0x200, 0x20040000u, 0x0800C208u, 0x0800C000u + length);
}

#define SIGNED_MAGIC 0x4749534Du /* "MSIG" */
#define SIGNED_FORMAT 1u
#define SIGNED_ECDSA_P256 1u
#define SIGNED_END (STM32_UPDATE_SIGNED_OFFSET + STM32_UPDATE_SIGNED_BYTES)
#define VECTORS 0x200u
_Static_assert(SIGNED_END <= VECTORS && STM32_UPDATE_HEAD_BYTES >= VECTORS,
               "the block is inside the slot header, which the first block of a scan holds");

bool stm32_update_image_signed(const uint8_t *head, stm32_update_signed_t *out) {
  const uint8_t *block = head + STM32_UPDATE_SIGNED_OFFSET;
  if (word(block) != SIGNED_MAGIC || (block[4] | block[5] << 8) != SIGNED_FORMAT ||
      block[6] != STM32_UPDATE_SIGNED_KIND || block[7] != SIGNED_ECDSA_P256 || block[14] ||
      block[15])
    return false;
  out->major = (uint16_t)(block[8] | block[9] << 8);
  out->minor = (uint16_t)(block[10] | block[11] << 8);
  out->patch = (uint16_t)(block[12] | block[13] << 8);
  out->build = word(block + 0x10);
  memcpy(out->signature, block + STM32_UPDATE_SIGNED_MESSAGE, 64);
  return true;
}

/* The block of `head` is for an image of `length` bytes, the bytes after it up to the vector
 * table are erased, and the signature verifies with the key of this image. The payload digest
 * inside the block is the caller's to compare. */
static bool signed_by_us(const uint8_t *head, uint32_t length) {
  const uint8_t *block = head + STM32_UPDATE_SIGNED_OFFSET;
  stm32_update_signed_t fields;
  uint8_t hash[32];
  sha_t sha;
  if (!stm32_update_image_signed(head, &fields) || word(block + 0x14) != length)
    return false;
  for (uint32_t i = SIGNED_END; i < VECTORS; ++i)
    if (head[i] != 0xFF)
      return false;
  bool ok = sha_begin(&sha) && sha_add(&sha, block, STM32_UPDATE_SIGNED_MESSAGE);
  return sha_end(&sha, ok, hash) && ecdsa_ok(stm32_update_signing_key, hash, fields.signature);
}

bool stm32_update_store_admit(stm32_update_kind_t kind, const uint8_t *head, uint32_t length) {
  if (kind == STM32_UPDATE_EEPROM)
    return length == STM32_UPDATE_EEPROM_BYTES;
  if (kind != STM32_UPDATE_APP && kind != STM32_UPDATE_STOCK)
    return false;
  if (PURIFIER_RAW_LOADER && (kind == STM32_UPDATE_APP) != (length == APP_BYTES))
    return false;
  if (PURIFIER_MEB1 && kind == STM32_UPDATE_STOCK && !elite_head(head, length))
    return false;
  return stm32_update_image_head(head, length) &&
         (kind != STM32_UPDATE_APP || signed_by_us(head, length));
}

/* The checks inside a transfer file, over its bytes as they pass, and the model name an original
 * one carries: 4 and 4 Pro files are alike in everything else. */
typedef struct {
  uint32_t size, at, crc, named;
  uint32_t inner, inner_named; /* Elite: the CRC of the application alone */
  uint8_t sum, xor, checks[2], matched;
  bool model;
} envelope_t;
static void envelope_add(envelope_t *e, const uint8_t *data, size_t size) {
  const char *model = MIOT_PRODUCT_MODEL; /* no part of it repeats its start */
  for (size_t i = 0; i < size; ++i, ++e->at) {
    e->matched = data[i] == (uint8_t)model[e->matched] ? e->matched + 1 : data[i] == model[0];
    if (!model[e->matched]) {
      e->model = true;
      e->matched = 0;
    }
    if (PURIFIER_MEB1) {
      if (e->at < 4u)
        e->inner_named |= (uint32_t)data[i] << (8u * e->at);
      else if (e->at >= 8u && e->at < e->size - 4u)
        e->inner = stm32_update_crc(e->inner, data + i, 1);
    } else if (e->at < e->size - 6u) {
      e->sum = (uint8_t)(e->sum + data[i]);
      e->xor ^= data[i];
    } else if (e->at < e->size - 4u)
      e->checks[e->at - (e->size - 6u)] = data[i];
    if (e->at < e->size - 4u)
      e->crc = stm32_update_crc(e->crc, data + i, 1);
    else
      e->named |= (uint32_t)data[i] << (8u * (e->at - (e->size - 4u)));
  }
}
static bool envelope_ok(const envelope_t *e) {
  return e->at == e->size && e->crc == e->named &&
         (PURIFIER_MEB1 ? e->inner == e->inner_named
                        : e->sum == e->checks[0] && e->xor == e->checks[1]);
}

static bool labelled(void) {
  label_t label;
  return storage_map_mcu_images_read(0, &label, sizeof(label)) == 0 && label.magic == LABEL_MAGIC &&
         label.format == STM32_UPDATE_STORE_FORMAT;
}

/* One pass over the content of a slot as it is on flash: its digest and, for an MCU image,
 * whether it is a slot image the stock bootloader would accept and start; for this project's
 * firmware, whether it is the image its signature names. */
static bool scan(stm32_update_kind_t kind, const slot_t *slot, uint32_t length,
                 uint8_t digest[32]) {
  uint8_t block[STM32_UPDATE_HEAD_BYTES + 0x38], named[32], payload_digest[32];
  sha_t sha, payload;
  uint32_t crc = 0, expected = 0;
  const bool app = kind == STM32_UPDATE_APP;
  bool ok = sha_begin(&sha), signed_ok = !app;
  bool payload_ok = app && sha_begin(&payload);
  envelope_t envelope = {.size = app ? length - VECTORS : length};
  for (uint32_t offset = 0; ok && offset < length;) {
    size_t part = length - offset < sizeof(block) ? length - offset : sizeof(block);
    ok = storage_map_mcu_images_read(slot->header + SECTOR + offset, block, part) == 0 &&
         sha_add(&sha, block, part);
    if (ok && slot->image) {
      size_t skip = app && !offset ? VECTORS : 0;
      if (PURIFIER_COMPANION)
        envelope_add(&envelope, block + skip, part - skip);
      if (!offset) {
        /* The first block is whole: the shortest image is longer than it. */
        ok = stm32_update_store_admit(kind, block, length);
        expected = word(block);
        crc = stm32_update_crc(0, block + 8, part - 8);
        if (app) {
          memcpy(named, block + STM32_UPDATE_SIGNED_OFFSET + 0x20, 32);
          payload_ok = payload_ok && sha_add(&payload, block + VECTORS, part - VECTORS);
        }
      } else {
        crc = stm32_update_crc(crc, block, part);
        payload_ok = payload_ok && sha_add(&payload, block, part);
      }
    }
    offset += part;
  }
  if (app)
    signed_ok =
        sha_end(&payload, payload_ok && ok, payload_digest) && !memcmp(payload_digest, named, 32);
  /* An original image has no header: its own checks stand in for the slot CRC, and the model name
   * for the kind. */
  if (PURIFIER_COMPANION && slot->image && (!envelope_ok(&envelope) || (!app && !envelope.model)))
    ok = false;
  if (PURIFIER_COMPANION && !app)
    crc = expected;
  return sha_end(&sha, ok, digest) && (!slot->image || crc == expected) && signed_ok;
}

bool stm32_update_store_verify(stm32_update_kind_t kind, uint32_t *length, uint8_t sha256[32]) {
  slot_t slot;
  header_t header;
  uint8_t digest[32];
  if (!slot_of(kind, &slot) || !labelled() ||
      storage_map_mcu_images_read(slot.header, &header, sizeof(header)) != 0 ||
      header.magic != HEADER_MAGIC || header.format != STM32_UPDATE_STORE_FORMAT ||
      header.kind != kind || header.zero || header.commit != COMMITTED ||
      header.length < slot.minimum || header.length > slot.maximum ||
      header.crc != stm32_update_crc(0, (const uint8_t *)&header, offsetof(header_t, crc)) ||
      !scan(kind, &slot, header.length, digest) || memcmp(digest, header.sha256, 32))
    return false;
  if (length)
    *length = header.length;
  if (sha256)
    memcpy(sha256, digest, 32);
  return true;
}

bool stm32_update_store_begin(stm32_update_writer_t *writer, stm32_update_kind_t kind,
                              uint32_t length) {
  slot_t slot;
  if (!slot_of(kind, &slot) || length < slot.minimum || length > slot.maximum)
    return false;
  if (!labelled()) {
    /* Not this store's partition yet, whatever it holds: all of it goes, and the label is
     * written when nothing else is left. An interrupted erase is repeated by the next begin. */
    const label_t label = {LABEL_MAGIC, STM32_UPDATE_STORE_FORMAT};
    if (storage_map_mcu_images_erase(0, STORAGE_MCU_IMAGES_BYTES) != 0 ||
        storage_map_mcu_images_write(0, &label, sizeof(label)) != 0 || !labelled())
      return false;
  }
  /* The header first: from its erase on the slot is absent. */
  if (storage_map_mcu_images_erase(slot.header, SECTOR) != 0 ||
      storage_map_mcu_images_erase(slot.header + SECTOR, (length + SECTOR - 1) / SECTOR * SECTOR) !=
          0)
    return false;
  writer->kind = kind;
  writer->length = length;
  writer->written = 0;
  if (sha_begin(&writer->sha))
    return true;
  sha_end(&writer->sha, false, NULL);
  return false;
}

bool stm32_update_store_append(stm32_update_writer_t *writer, const uint8_t *data, size_t size) {
  slot_t slot;
  if (!slot_of(writer->kind, &slot) || size > writer->length - writer->written ||
      !sha_add(&writer->sha, data, size) ||
      storage_map_mcu_images_write(slot.header + SECTOR + writer->written, data, size) != 0)
    return false;
  writer->written += size;
  return true;
}

bool stm32_update_store_commit(stm32_update_writer_t *writer, const uint8_t sha256[32]) {
  slot_t slot;
  header_t header = {
      HEADER_MAGIC, STM32_UPDATE_STORE_FORMAT, (uint8_t)writer->kind, 0, writer->length, {0}, 0, 0};
  const uint32_t committed = COMMITTED;
  uint8_t digest[32];
  static const uint8_t any[32];
  uint8_t appended[32];
  bool whole = sha256 && writer->written == writer->length;
  if (!sha_end(&writer->sha, whole, appended))
    return false;
  if (writer->kind == STM32_UPDATE_APP && !memcmp(sha256, any, 32))
    sha256 = appended;
  if (memcmp(appended, sha256, 32) || !slot_of(writer->kind, &slot) || !labelled() ||
      !scan(writer->kind, &slot, writer->length, digest) || memcmp(digest, sha256, 32))
    return false;
  memcpy(header.sha256, digest, 32);
  header.crc = stm32_update_crc(0, (const uint8_t *)&header, offsetof(header_t, crc));
  /* The marker is a write of its own, after everything it vouches for is on flash. */
  return storage_map_mcu_images_write(slot.header, &header, HEADER_SEALED) == 0 &&
         storage_map_mcu_images_write(slot.header + HEADER_SEALED, &committed, sizeof(committed)) ==
             0 &&
         stm32_update_store_verify(writer->kind, NULL, NULL);
}

bool stm32_update_store_read(stm32_update_kind_t kind, uint32_t offset, uint8_t *data,
                             size_t size) {
  slot_t slot;
  return slot_of(kind, &slot) && offset <= slot.maximum && size <= slot.maximum - offset &&
         storage_map_mcu_images_read(slot.header + SECTOR + offset, data, size) == 0;
}

bool stm32_update_store_offer(stm32_update_kind_t kind, bool without_backup, uint32_t *length,
                              uint32_t *crc, uint8_t sha256[32]) {
  uint8_t field[4];
  if ((kind != STM32_UPDATE_APP && kind != STM32_UPDATE_STOCK) ||
      (kind == STM32_UPDATE_APP && !without_backup &&
       !stm32_update_store_verify(STM32_UPDATE_STOCK, NULL, NULL)) ||
      !stm32_update_store_verify(kind, length, sha256) ||
      !stm32_update_store_read(kind, 0, field, sizeof(field)))
    return false;
  *crc = word(field);
  return true;
}

uint32_t stm32_update_store_payload(stm32_update_kind_t kind, uint32_t length, uint32_t *offset) {
  *offset = PURIFIER_COMPANION && kind == STM32_UPDATE_APP ? VECTORS : 0;
  return PURIFIER_RAW_LOADER ? STM32_UPDATE_RAW_SENT : length - *offset;
}

bool stm32_update_store_source(void *context, uint32_t offset, uint8_t *data, size_t size) {
  const stm32_update_kind_t kind = *(const stm32_update_kind_t *)context;
  uint32_t start;
  (void)stm32_update_store_payload(kind, 0, &start);
  return stm32_update_store_read(kind, start + offset, data, size);
}

#if PURIFIER_WITH_RAW_LOADER
#define PENDING_MAGIC 0x5055434Du /* "MCUP" */
typedef struct {
  uint32_t magic, kind;
  uint8_t sha256[32];
  uint32_t crc; /* of the 40 bytes before it: a record cut short is none */
} pending_t;
_Static_assert(sizeof(pending_t) == 44, "on-flash layout");

static bool pending_read(pending_t *record) {
  return labelled() &&
         storage_map_mcu_images_read(STM32_UPDATE_PENDING_OFFSET, record, sizeof *record) == 0 &&
         record->magic == PENDING_MAGIC &&
         (record->kind == STM32_UPDATE_APP || record->kind == STM32_UPDATE_STOCK) &&
         record->crc == stm32_update_crc(0, (const uint8_t *)record, offsetof(pending_t, crc));
}
bool stm32_update_store_pending_set(stm32_update_kind_t kind, const uint8_t sha256[32]) {
  pending_t record = {PENDING_MAGIC, (uint32_t)kind, {0}, 0}, back;
  memcpy(record.sha256, sha256, 32);
  record.crc = stm32_update_crc(0, (const uint8_t *)&record, offsetof(pending_t, crc));
  if (pending_read(&back) && !memcmp(&back, &record, sizeof record))
    return true;
  return labelled() && storage_map_mcu_images_erase(STM32_UPDATE_PENDING_OFFSET, SECTOR) == 0 &&
         storage_map_mcu_images_write(STM32_UPDATE_PENDING_OFFSET, &record, sizeof record) == 0 &&
         pending_read(&back) && !memcmp(&back, &record, sizeof record);
}
bool stm32_update_store_pending_recorded(void) {
  pending_t record;
  return pending_read(&record);
}
bool stm32_update_store_pending(stm32_update_kind_t *kind) {
  pending_t record;
  uint8_t digest[32];
  if (!pending_read(&record) ||
      !stm32_update_store_verify((stm32_update_kind_t)record.kind, NULL, digest) ||
      memcmp(digest, record.sha256, 32))
    return false;
  *kind = (stm32_update_kind_t)record.kind;
  return true;
}
bool stm32_update_store_pending_clear(void) {
  pending_t record;
  return !pending_read(&record) ||
         storage_map_mcu_images_erase(STM32_UPDATE_PENDING_OFFSET, SECTOR) == 0;
}
#endif

uint32_t stm32_update_crc32c(uint32_t crc, const uint8_t *data, size_t size) {
  while (size--) {
    crc ^= *data++;
    for (unsigned bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ (0x82F63B78u & (0u - (crc & 1u)));
  }
  return crc;
}

bool stm32_update_store_eeprom_crc32c(uint32_t *crc32c) {
  uint8_t block[256];
  uint32_t crc = 0xFFFFFFFFu;
  if (!stm32_update_store_verify(STM32_UPDATE_EEPROM, NULL, NULL))
    return false;
  for (uint32_t offset = 0; offset < STM32_UPDATE_EEPROM_BYTES; offset += sizeof(block)) {
    if (!stm32_update_store_read(STM32_UPDATE_EEPROM, offset, block, sizeof(block)))
      return false;
    crc = stm32_update_crc32c(crc, block, sizeof(block));
  }
  *crc32c = ~crc;
  return true;
}
