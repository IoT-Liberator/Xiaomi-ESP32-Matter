#include "factory_record.h"
#include "boot_health_core.h"
#include "factory_entropy.h"
#include "onboarding_payload.h"
#include "storage_map.h"
#include <nvs.h>
#include <string.h>

/* The seal, byte for byte: "3HFR", version, passcode (4, little-endian), discriminator (2),
 * iteration count (4), salt, verifier, unique id, CRC-32 of everything before it. */
#define SEAL_VERSION 1
#define SEAL_HEADER_BYTES 5
#define SEAL_BYTES                                                                                 \
  (SEAL_HEADER_BYTES + 4 + 2 + 4 + FACTORY_RECORD_SALT_BYTES + FACTORY_RECORD_VERIFIER_BYTES +     \
   FACTORY_RECORD_UNIQUE_ID_BYTES + 4)
#define BASE64_SIZE(bytes) (((bytes) + 2) / 3 * 4 + 1)
/* Longest text the provider's keys hold: the verifier in base64. */
#define TEXT_SIZE BASE64_SIZE(FACTORY_RECORD_VERIFIER_BYTES)

_Static_assert(SEAL_BYTES == 164, "seal layout");
_Static_assert(FACTORY_RECORD_SERIAL_SIZE <= TEXT_SIZE, "text buffer");

static void wipe(void *memory, size_t size) {
  volatile uint8_t *bytes = (volatile uint8_t *)memory;
  while (size--)
    *bytes++ = 0;
}

static void put32(uint8_t *out, uint32_t value) {
  for (unsigned i = 0; i < 4; ++i)
    out[i] = (uint8_t)(value >> (8 * i));
}

static uint32_t get32(const uint8_t *in) {
  return (uint32_t)in[0] | (uint32_t)in[1] << 8 | (uint32_t)in[2] << 16 | (uint32_t)in[3] << 24;
}

static bool record_valid(const factory_record_t *record) {
  return onboarding_passcode_valid(record->passcode) &&
         record->discriminator <= ONBOARDING_DISCRIMINATOR_MAX && record->iterations >= 1000 &&
         record->iterations <= 100000 &&
         record->verifier[32] == 0x04; /* L is an uncompressed point */
}

static void seal_write(const factory_record_t *record, uint8_t seal[SEAL_BYTES]) {
  uint8_t *cursor = seal;
  memcpy(cursor, "3HFR", 4);
  cursor[4] = SEAL_VERSION;
  cursor += SEAL_HEADER_BYTES;
  put32(cursor, record->passcode);
  cursor += 4;
  *cursor++ = (uint8_t)record->discriminator;
  *cursor++ = (uint8_t)(record->discriminator >> 8);
  put32(cursor, record->iterations);
  cursor += 4;
  memcpy(cursor, record->salt, sizeof(record->salt));
  cursor += sizeof(record->salt);
  memcpy(cursor, record->verifier, sizeof(record->verifier));
  cursor += sizeof(record->verifier);
  memcpy(cursor, record->unique_id, sizeof(record->unique_id));
  cursor += sizeof(record->unique_id);
  put32(cursor, boot_health_crc32(seal, SEAL_BYTES - 4));
}

static bool seal_read(const uint8_t seal[SEAL_BYTES], factory_record_t *record) {
  if (memcmp(seal, "3HFR", 4) != 0 || seal[4] != SEAL_VERSION ||
      get32(seal + SEAL_BYTES - 4) != boot_health_crc32(seal, SEAL_BYTES - 4))
    return false;
  const uint8_t *cursor = seal + SEAL_HEADER_BYTES;
  record->passcode = get32(cursor);
  cursor += 4;
  record->discriminator = (uint16_t)(cursor[0] | cursor[1] << 8);
  cursor += 2;
  record->iterations = get32(cursor);
  cursor += 4;
  memcpy(record->salt, cursor, sizeof(record->salt));
  cursor += sizeof(record->salt);
  memcpy(record->verifier, cursor, sizeof(record->verifier));
  cursor += sizeof(record->verifier);
  memcpy(record->unique_id, cursor, sizeof(record->unique_id));
  return record_valid(record);
}

/* Standard base64 with padding, as the provider decodes it. */
static void base64(const uint8_t *in, size_t size, char *out) {
  static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  for (size_t i = 0; i < size; i += 3) {
    size_t left = size - i;
    uint32_t group = (uint32_t)in[i] << 16 | (left > 1 ? (uint32_t)in[i + 1] << 8 : 0) |
                     (left > 2 ? in[i + 2] : 0);
    *out++ = alphabet[group >> 18];
    *out++ = alphabet[group >> 12 & 63];
    *out++ = left > 1 ? alphabet[group >> 6 & 63] : '=';
    *out++ = left > 2 ? alphabet[group & 63] : '=';
  }
  *out = '\0';
}

/* Uniform over the valid passcodes: 27 random bits, drawn again until they are one. About three
 * draws in four succeed; the bound only keeps a source that is stuck from looping for ever. */
static bool draw(factory_record_t *record) {
  uint8_t bytes[4];
  bool drawn = false;
  for (unsigned attempt = 0; attempt < 64 && !drawn; ++attempt) {
    if (!factory_entropy_fill(bytes, sizeof(bytes)))
      return false;
    record->passcode = get32(bytes) & 0x7FFFFFFu;
    drawn = onboarding_passcode_valid(record->passcode);
  }
  if (!drawn || !factory_entropy_fill(bytes, 2))
    return false;
  record->discriminator = (uint16_t)((bytes[0] | bytes[1] << 8) & ONBOARDING_DISCRIMINATOR_MAX);
  record->iterations = FACTORY_RECORD_ITERATIONS;
  bool filled = factory_entropy_fill(record->salt, sizeof(record->salt)) &&
                factory_entropy_fill(record->unique_id, sizeof(record->unique_id));
  wipe(bytes, sizeof(bytes));
  return filled;
}

/* New values for a record: drawn inside the bracket, the verifier computed from them. */
static factory_record_status_t generate(factory_record_t *record) {
  if (!draw(record))
    return FACTORY_RECORD_ENTROPY;
  if (!factory_record_compute_verifier(record->passcode, record->salt, sizeof(record->salt),
                                       record->iterations, record->verifier) ||
      !record_valid(record))
    return FACTORY_RECORD_VERIFIER;
  return FACTORY_RECORD_CREATED;
}

/* Writes a seal under a key that holds none, and reads it back. NVS creates a value as a whole:
 * after a power cut the key is absent or complete. A seal is never written over another one
 * (the pinned NVS can lose a blob at one instant of its replacement, docs/STORAGE_MAP.md). */
static bool store(nvs_handle_t handle, const char *key, const factory_record_t *record) {
  uint8_t seal[SEAL_BYTES], stored[SEAL_BYTES];
  size_t size = sizeof(stored);
  seal_write(record, seal);
  bool written = nvs_set_blob(handle, key, seal, sizeof(seal)) == ESP_OK &&
                 nvs_commit(handle) == ESP_OK &&
                 nvs_get_blob(handle, key, stored, &size) == ESP_OK && size == sizeof(seal) &&
                 !memcmp(seal, stored, sizeof(seal));
  wipe(seal, sizeof(seal));
  wipe(stored, sizeof(stored));
  return written;
}

static bool erase(nvs_handle_t handle, const char *key) {
  esp_err_t error = nvs_erase_key(handle, key);
  return (error == ESP_OK || error == ESP_ERR_NVS_NOT_FOUND) && nvs_commit(handle) == ESP_OK;
}

static factory_record_status_t create(nvs_handle_t handle, factory_record_t *record) {
  factory_record_status_t status = generate(record);
  if (status != FACTORY_RECORD_CREATED)
    return status;
  if (store(handle, FACTORY_RECORD_KEY, record))
    return FACTORY_RECORD_CREATED;
  /* A seal that does not read back was never a record: it is removed, so that the next start
   * draws again instead of finding something it cannot use. */
  (void)nvs_erase_key(handle, FACTORY_RECORD_KEY);
  return FACTORY_RECORD_STORAGE;
}

/* The seal as it is on flash under `key`. NOT_FOUND is the only answer that permits a new one.
 * `crc` (may be NULL) receives the seal's CRC when it is valid. */
static factory_record_status_t load(nvs_handle_t handle, const char *key, factory_record_t *record,
                                    bool *absent, uint32_t *crc) {
  uint8_t seal[SEAL_BYTES];
  size_t size = 0;
  *absent = false;
  esp_err_t error = nvs_get_blob(handle, key, NULL, &size);
  if (error == ESP_ERR_NVS_NOT_FOUND) {
    *absent = true;
    return FACTORY_RECORD_STORAGE;
  }
  if (error != ESP_OK)
    return FACTORY_RECORD_STORAGE;
  if (size != sizeof(seal))
    return FACTORY_RECORD_FOREIGN;
  if (nvs_get_blob(handle, key, seal, &size) != ESP_OK || size != sizeof(seal))
    return FACTORY_RECORD_STORAGE;
  bool valid = seal_read(seal, record);
  if (valid && crc)
    *crc = get32(seal + SEAL_BYTES - 4);
  wipe(seal, sizeof(seal));
  return valid ? FACTORY_RECORD_READY : FACTORY_RECORD_FOREIGN;
}

/* The candidate, complete on flash under FACTORY_RECORD_NEXT_KEY, becomes the record: the old
 * seal is removed, the candidate is written under the record's key, and only then is the
 * candidate removed. At every instant one complete seal is in force: the record's key when it
 * holds one, otherwise the candidate (factory_record_ensure()). */
static factory_record_status_t adopt(nvs_handle_t handle, const factory_record_t *candidate,
                                     factory_record_t *record) {
  if (!erase(handle, FACTORY_RECORD_KEY))
    return FACTORY_RECORD_STORAGE;
  if (!store(handle, FACTORY_RECORD_KEY, candidate)) {
    (void)nvs_erase_key(handle, FACTORY_RECORD_KEY); /* the candidate is still there */
    return FACTORY_RECORD_STORAGE;
  }
  *record = *candidate;
  /* Leftovers only: a later start removes them if this does not. */
  (void)erase(handle, FACTORY_RECORD_NEXT_KEY);
  (void)erase(handle, FACTORY_RECORD_RENEW_KEY);
  return FACTORY_RECORD_CREATED;
}

/* The owner asked for a new record and `record` is the one asked about. A candidate an earlier
 * start completed is used; otherwise one is drawn and written beside the record. Without
 * entropy, or when the candidate cannot be written, the record stays as it is (READY) and the
 * next start tries again. */
static factory_record_status_t renew(nvs_handle_t handle, factory_record_t *record,
                                     factory_record_t *candidate, bool complete) {
  if (!complete) {
    if (generate(candidate) != FACTORY_RECORD_CREATED)
      return FACTORY_RECORD_READY;
    if (!store(handle, FACTORY_RECORD_NEXT_KEY, candidate)) {
      (void)erase(handle, FACTORY_RECORD_NEXT_KEY);
      return FACTORY_RECORD_READY;
    }
  }
  return adopt(handle, candidate, record);
}

/* One key of the provider. A copy that already reads as wanted is not written again, so a start
 * with a complete record writes nothing. */
static bool copy_u32(nvs_handle_t handle, const char *key, uint32_t wanted) {
  uint32_t stored = 0;
  if (nvs_get_u32(handle, key, &stored) == ESP_OK && stored == wanted)
    return true;
  esp_err_t erased = nvs_erase_key(handle, key);
  return (erased == ESP_OK || erased == ESP_ERR_NVS_NOT_FOUND) &&
         nvs_set_u32(handle, key, wanted) == ESP_OK &&
         nvs_get_u32(handle, key, &stored) == ESP_OK && stored == wanted;
}

static bool copy_text(nvs_handle_t handle, const char *key, const char *wanted) {
  char stored[TEXT_SIZE];
  size_t size = sizeof(stored), length = strlen(wanted);
  if (length >= sizeof(stored))
    return false;
  bool same = nvs_get_str(handle, key, stored, &size) == ESP_OK && size == length + 1 &&
              !memcmp(stored, wanted, size);
  if (!same) {
    esp_err_t erased = nvs_erase_key(handle, key);
    size = sizeof(stored);
    same = (erased == ESP_OK || erased == ESP_ERR_NVS_NOT_FOUND) &&
           nvs_set_str(handle, key, wanted) == ESP_OK &&
           nvs_get_str(handle, key, stored, &size) == ESP_OK && size == length + 1 &&
           !memcmp(stored, wanted, size);
  }
  wipe(stored, sizeof(stored));
  return same;
}

static bool copy_blob(nvs_handle_t handle, const char *key, const uint8_t *wanted, size_t bytes) {
  uint8_t stored[FACTORY_RECORD_UNIQUE_ID_BYTES];
  size_t size = sizeof(stored);
  if (bytes > sizeof(stored))
    return false;
  if (nvs_get_blob(handle, key, stored, &size) == ESP_OK && size == bytes &&
      !memcmp(stored, wanted, bytes))
    return true;
  esp_err_t erased = nvs_erase_key(handle, key);
  size = sizeof(stored);
  return (erased == ESP_OK || erased == ESP_ERR_NVS_NOT_FOUND) &&
         nvs_set_blob(handle, key, wanted, bytes) == ESP_OK &&
         nvs_get_blob(handle, key, stored, &size) == ESP_OK && size == bytes &&
         !memcmp(stored, wanted, bytes);
}

/* Key names, types and encodings as ESP32FactoryDataProvider and ESP32Config of the pinned
 * connectedhomeip read them (tests/factory_record_test.c lists the source lines). */
static bool copy_all(nvs_handle_t handle, const factory_record_t *record,
                     const factory_instance_t *instance) {
  char text[TEXT_SIZE];
  bool copied = copy_u32(handle, "discriminator", record->discriminator) &&
                copy_u32(handle, "iteration-count", record->iterations);
  base64(record->salt, sizeof(record->salt), text);
  copied = copied && copy_text(handle, "salt", text);
  base64(record->verifier, sizeof(record->verifier), text);
  copied = copied && copy_text(handle, "verifier", text);
  wipe(text, sizeof(text));
  return copied && copy_blob(handle, "rd-id-uid", record->unique_id, sizeof(record->unique_id)) &&
         copy_text(handle, "serial-num", instance->serial_number) &&
         copy_u32(handle, "vendor-id", instance->vendor_id) &&
         copy_text(handle, "vendor-name", instance->vendor_name) &&
         copy_u32(handle, "product-id", instance->product_id) &&
         copy_text(handle, "product-name", instance->product_name) &&
         copy_u32(handle, "hardware-ver", instance->hardware_version) &&
         copy_text(handle, "hw-ver-str", instance->hardware_version_string) &&
         nvs_commit(handle) == ESP_OK;
}

factory_record_status_t factory_record_ensure(const factory_instance_t *instance,
                                              factory_record_t *out) {
  factory_record_t record, candidate;
  nvs_handle_t handle;
  memset(&record, 0, sizeof(record));
  memset(&candidate, 0, sizeof(candidate));
  if (out)
    memset(out, 0, sizeof(*out));
  if (!instance || !instance->vendor_name || !instance->product_name ||
      !instance->hardware_version_string || !instance->serial_number ||
      strlen(instance->serial_number) >= FACTORY_RECORD_SERIAL_SIZE)
    return FACTORY_RECORD_ARGUMENT;
  if (nvs_open_from_partition(storage_map_nvs_label(STORAGE_FACTORY), FACTORY_RECORD_NAMESPACE,
                              NVS_READWRITE, &handle) != ESP_OK)
    return FACTORY_RECORD_STORAGE;
  bool absent, no_candidate;
  uint32_t crc = 0, asked = 0;
  factory_record_status_t status = load(handle, FACTORY_RECORD_KEY, &record, &absent, &crc);
  bool complete = load(handle, FACTORY_RECORD_NEXT_KEY, &candidate, &no_candidate, NULL) ==
                  FACTORY_RECORD_READY;
  bool requested = nvs_get_u32(handle, FACTORY_RECORD_RENEW_KEY, &asked) == ESP_OK;
  if (absent && complete)
    status = adopt(handle, &candidate, &record); /* a renewal was cut after the old seal went */
  else if (absent)
    status = create(handle, &record);
  else if (status == FACTORY_RECORD_READY && requested && asked == crc)
    status = renew(handle, &record, &candidate, complete);
  if (status == FACTORY_RECORD_READY && !no_candidate)
    (void)erase(handle, FACTORY_RECORD_NEXT_KEY); /* torn, or of a request that is gone */
  if (status == FACTORY_RECORD_READY && requested && asked != crc)
    (void)erase(handle, FACTORY_RECORD_RENEW_KEY); /* about a seal that is no longer in force */
  if ((status == FACTORY_RECORD_READY || status == FACTORY_RECORD_CREATED) &&
      !copy_all(handle, &record, instance))
    status = FACTORY_RECORD_STORAGE;
  nvs_close(handle);
  if (out && (status == FACTORY_RECORD_READY || status == FACTORY_RECORD_CREATED))
    *out = record;
  wipe(&record, sizeof(record));
  wipe(&candidate, sizeof(candidate));
  return status;
}

factory_record_status_t factory_record_start(const factory_instance_t *instance,
                                             bool (*self_check)(void)) {
  /* Without the bracket an existing record still starts; a new one cannot be drawn, because
   * every draw then fails. */
  bool bracket = factory_entropy_open();
  factory_record_status_t status = factory_record_ensure(instance, NULL);
  if ((status == FACTORY_RECORD_READY || status == FACTORY_RECORD_CREATED) && self_check &&
      !self_check())
    status = FACTORY_RECORD_SELF_CHECK;
  if (bracket)
    factory_entropy_close();
  return status;
}

bool factory_record_read(factory_record_t *out) {
  nvs_handle_t handle;
  bool absent;
  if (!out)
    return false;
  memset(out, 0, sizeof(*out));
  if (nvs_open_from_partition(storage_map_nvs_label(STORAGE_FACTORY), FACTORY_RECORD_NAMESPACE,
                              NVS_READONLY, &handle) != ESP_OK)
    return false;
  bool valid = load(handle, FACTORY_RECORD_KEY, out, &absent, NULL) == FACTORY_RECORD_READY;
  nvs_close(handle);
  if (!valid)
    wipe(out, sizeof(*out));
  return valid;
}

bool factory_record_request_renewal(void) {
  factory_record_t record;
  nvs_handle_t handle;
  bool absent;
  uint32_t crc = 0, stored = 0;
  if (nvs_open_from_partition(storage_map_nvs_label(STORAGE_FACTORY), FACTORY_RECORD_NAMESPACE,
                              NVS_READWRITE, &handle) != ESP_OK)
    return false;
  bool asked = load(handle, FACTORY_RECORD_KEY, &record, &absent, &crc) == FACTORY_RECORD_READY &&
               nvs_set_u32(handle, FACTORY_RECORD_RENEW_KEY, crc) == ESP_OK &&
               nvs_commit(handle) == ESP_OK &&
               nvs_get_u32(handle, FACTORY_RECORD_RENEW_KEY, &stored) == ESP_OK && stored == crc;
  nvs_close(handle);
  wipe(&record, sizeof(record));
  return asked;
}
