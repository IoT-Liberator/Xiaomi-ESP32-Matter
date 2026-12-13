/* The factory record (main/factory_record.c) on a model of its storage:
 * the storage map, a typed key-value store that can lose power before any write,
 * a deterministic stand-in for the entropy bracket, and a reference SPAKE2+ verifier (OpenSSL).
 * Every value here is synthetic; the test prints none of them. */
#include "factory_entropy.h"
#include "factory_record.h"
#include "nvs.h"
#include "onboarding_payload.h"
#include "storage_map.h"
#include <assert.h>
#include <openssl/bn.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/obj_mac.h>
#include <stdio.h>
#include <string.h>

/* ---- Entropy stand-in: the bracket of main/factory_entropy.h over a seeded generator. ---- */
static struct {
  uint64_t state;
  bool open, refuse;
  unsigned opens, closes, fills, bytes;
  int fail_fill_at; /* index of the fill that fails; negative: none */
  /* Values handed out first to four-byte draws: the passcode draws. */
  uint32_t forced[80];
  unsigned forced_count, forced_used;
  bool stuck; /* every byte zero */
} entropy;

static void entropy_reset(uint64_t seed) {
  memset(&entropy, 0, sizeof(entropy));
  entropy.state = seed;
  entropy.fail_fill_at = -1;
}
bool factory_entropy_open(void) {
  if (entropy.refuse || entropy.open)
    return false;
  entropy.open = true;
  ++entropy.opens;
  return true;
}
bool factory_entropy_fill(void *out, size_t size) {
  uint8_t *bytes = out;
  if (!entropy.open || (int)entropy.fills == entropy.fail_fill_at) {
    ++entropy.fills;
    return false;
  }
  ++entropy.fills;
  entropy.bytes += (unsigned)size;
  if (size == 4 && entropy.forced_used < entropy.forced_count) {
    uint32_t value = entropy.forced[entropy.forced_used++];
    for (unsigned i = 0; i < 4; ++i)
      bytes[i] = (uint8_t)(value >> (8 * i));
    return true;
  }
  for (size_t i = 0; i < size; ++i) {
    entropy.state = entropy.state * 6364136223846793005ull + 1442695040888963407ull;
    bytes[i] = entropy.stuck ? 0 : (uint8_t)(entropy.state >> 56);
  }
  return true;
}
void factory_entropy_close(void) {
  if (entropy.open)
    ++entropy.closes;
  entropy.open = false;
}

/* ---- Reference verifier: PBKDF2-HMAC-SHA256 to w0s and w1s (40 bytes each), both reduced
 * modulo the order of P-256; the verifier is w0 and L = w1 * G (Matter specification; the pinned
 * connectedhomeip's scripts/tools/spake2p/spake2p.py computes the same). ---- */
static unsigned verifier_calls;
static bool verifier_fails;
bool factory_record_compute_verifier(uint32_t passcode, const uint8_t *salt, size_t salt_bytes,
                                     uint32_t iterations,
                                     uint8_t verifier[FACTORY_RECORD_VERIFIER_BYTES]) {
  ++verifier_calls;
  if (verifier_fails)
    return false;
  uint8_t pin[4] = {(uint8_t)passcode, (uint8_t)(passcode >> 8), (uint8_t)(passcode >> 16),
                    (uint8_t)(passcode >> 24)};
  uint8_t ws[80];
  if (!PKCS5_PBKDF2_HMAC((const char *)pin, sizeof(pin), salt, (int)salt_bytes, (int)iterations,
                         EVP_sha256(), sizeof(ws), ws))
    return false;
  EC_GROUP *group = EC_GROUP_new_by_curve_name(NID_X9_62_prime256v1);
  BN_CTX *context = BN_CTX_new();
  BIGNUM *order = BN_new(), *w0 = BN_bin2bn(ws, 40, NULL), *w1 = BN_bin2bn(ws + 40, 40, NULL);
  EC_POINT *point = EC_POINT_new(group);
  bool ok = EC_GROUP_get_order(group, order, context) && BN_nnmod(w0, w0, order, context) &&
            BN_nnmod(w1, w1, order, context) &&
            EC_POINT_mul(group, point, w1, NULL, NULL, context) &&
            BN_bn2binpad(w0, verifier, 32) == 32 &&
            EC_POINT_point2oct(group, point, POINT_CONVERSION_UNCOMPRESSED, verifier + 32, 65,
                               context) == 65;
  EC_POINT_free(point);
  BN_free(order);
  BN_free(w0);
  BN_free(w1);
  BN_CTX_free(context);
  EC_GROUP_free(group);
  return ok;
}

/* ---- Helpers ---- */
#define NAMESPACE FACTORY_RECORD_NAMESPACE
static const factory_instance_t instance = {0xFFF2,
                                            0x8001,
                                            1,
                                            "Development",
                                            "Mi Air Purifier 3H",
                                            "MB3 prototype",
                                            "0A1B2C3D4E5F"};
static const char *label; /* partition of the factory record */

static void fresh(uint64_t seed) {
  fake_nvs_reset();
  entropy_reset(seed);
  verifier_calls = 0;
  verifier_fails = false;
}
static bool usable(factory_record_status_t status) {
  return status == FACTORY_RECORD_READY || status == FACTORY_RECORD_CREATED;
}
static bool same(const factory_record_t *a, const factory_record_t *b) {
  return a->passcode == b->passcode && a->discriminator == b->discriminator &&
         a->iterations == b->iterations && !memcmp(a->salt, b->salt, sizeof(a->salt)) &&
         !memcmp(a->verifier, b->verifier, sizeof(a->verifier)) &&
         !memcmp(a->unique_id, b->unique_id, sizeof(a->unique_id));
}
static bool zero(const factory_record_t *record) {
  factory_record_t empty;
  memset(&empty, 0, sizeof(empty));
  return same(record, &empty);
}
static void put(const char *key, fake_nvs_type_t type, const void *value, size_t size) {
  nvs_handle_t handle;
  assert(nvs_open_from_partition(label, NAMESPACE, NVS_READWRITE, &handle) == ESP_OK);
  (void)nvs_erase_key(handle, key);
  esp_err_t error = type == FAKE_NVS_U32   ? nvs_set_u32(handle, key, *(const uint32_t *)value)
                    : type == FAKE_NVS_STR ? nvs_set_str(handle, key, value)
                                           : nvs_set_blob(handle, key, value, size);
  assert(error == ESP_OK);
  nvs_close(handle);
}
static void erase(const char *key) {
  nvs_handle_t handle;
  assert(nvs_open_from_partition(label, NAMESPACE, NVS_READWRITE, &handle) == ESP_OK);
  assert(nvs_erase_key(handle, key) == ESP_OK);
  nvs_close(handle);
}
static uint32_t crc32(const uint8_t *data, size_t size) {
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}
static void reseal(uint8_t *seal, size_t size) {
  uint32_t crc = crc32(seal, size - 4);
  for (unsigned i = 0; i < 4; ++i)
    seal[size - 4 + i] = (uint8_t)(crc >> (8 * i));
}

/* What ESP32FactoryDataProvider and its base classes read, at the pinned connectedhomeip
 * (src/platform/ESP32/ESP32FactoryDataProvider.cpp, ESP32Config.cpp, lines 53 to 84 for the
 * names): ReadConfigValue is nvs_get_u32, ReadConfigValueStr nvs_get_str, ReadConfigValueBin
 * nvs_get_blob; salt and verifier are base64 text that it decodes with Base64Decode32. */
static void check_provider_keys(const factory_record_t *record) {
  char salt[64], verifier[160];
  assert(EVP_EncodeBlock((uint8_t *)salt, record->salt, sizeof(record->salt)) == 44);
  assert(EVP_EncodeBlock((uint8_t *)verifier, record->verifier, sizeof(record->verifier)) == 132);
  uint32_t discriminator = record->discriminator, iterations = record->iterations;
  uint32_t vendor = instance.vendor_id, product = instance.product_id, hardware = 1;
  const struct {
    const char *key;
    fake_nvs_type_t type;
    const void *value;
    size_t size;
  } expected[] = {
      {"discriminator", FAKE_NVS_U32, &discriminator, 4},   /* GetSetupDiscriminator */
      {"iteration-count", FAKE_NVS_U32, &iterations, 4},    /* GetSpake2pIterationCount */
      {"salt", FAKE_NVS_STR, salt, 45},                     /* GetSpake2pSalt */
      {"verifier", FAKE_NVS_STR, verifier, 133},            /* GetSpake2pVerifier */
      {"rd-id-uid", FAKE_NVS_BLOB, record->unique_id, 16},  /* GetRotatingDeviceIdUniqueId */
      {"serial-num", FAKE_NVS_STR, "0A1B2C3D4E5F", 13},     /* GetSerialNumber */
      {"vendor-id", FAKE_NVS_U32, &vendor, 4},              /* GetVendorId */
      {"vendor-name", FAKE_NVS_STR, "Development", 12},     /* GetVendorName */
      {"product-id", FAKE_NVS_U32, &product, 4},            /* GetProductId */
      {"product-name", FAKE_NVS_STR, "Mi Air Purifier 3H", 19},     /* GetProductName */
      {"hardware-ver", FAKE_NVS_U32, &hardware, 4},         /* GetHardwareVersion */
      {"hw-ver-str", FAKE_NVS_STR, "MB3 prototype", 14},    /* GetHardwareVersionString */
  };
  size_t count = sizeof(expected) / sizeof(expected[0]);
  for (size_t i = 0; i < count; ++i) {
    const fake_nvs_entry_t *entry = fake_nvs_find(label, NAMESPACE, expected[i].key);
    assert(entry && entry->type == expected[i].type && entry->size == expected[i].size);
    assert(!memcmp(entry->data, expected[i].value, entry->size));
  }
  /* Nothing of the record is stored anywhere but in the factory namespace of its own partition:
   * not in Matter's partition, whose writes are weighed by the storage gate
   * (main/matter_store_gate.c), which only looks at that partition. */
  for (size_t i = 0; fake_nvs_at(i); ++i) {
    const fake_nvs_entry_t *entry = fake_nvs_at(i);
    if (!strcmp(entry->name, NAMESPACE))
      assert(!strcmp(entry->label, label));
    if (!strcmp(entry->label, storage_map_nvs_label(STORAGE_MATTER_KVS)))
      assert(strcmp(entry->name, NAMESPACE) && strcmp(entry->key, FACTORY_RECORD_KEY));
  }
  /* Those, the seal, and nothing else; the passcode is in no key but the seal. */
  assert(fake_nvs_count(label, NAMESPACE) == count + 1);
  const fake_nvs_entry_t *seal = fake_nvs_find(label, NAMESPACE, FACTORY_RECORD_KEY);
  assert(seal && seal->type == FAKE_NVS_BLOB && seal->size == 164);
  assert(!fake_nvs_find(label, NAMESPACE, "pin-code"));
  /* No attestation material belongs to the record: it is part of the image. */
  assert(!fake_nvs_find(label, NAMESPACE, "dac-cert") &&
         !fake_nvs_find(label, NAMESPACE, "dac-key") &&
         !fake_nvs_find(label, NAMESPACE, "pai-cert") &&
         !fake_nvs_find(label, NAMESPACE, "cert-dclrn"));
}

static void check_valid(const factory_record_t *record) {
  assert(onboarding_passcode_valid(record->passcode) && record->passcode < (1u << 27));
  assert(record->discriminator <= 4095);
  assert(record->iterations == 1000);
  uint8_t verifier[FACTORY_RECORD_VERIFIER_BYTES];
  unsigned calls = verifier_calls;
  assert(factory_record_compute_verifier(record->passcode, record->salt, sizeof(record->salt),
                                         record->iterations, verifier));
  verifier_calls = calls;
  assert(!memcmp(verifier, record->verifier, sizeof(verifier)));
}

/* A start as the unit makes it, without the self-check: the bracket around the record step. */
static factory_record_status_t start(const factory_instance_t *of, factory_record_t *record) {
  bool bracket = factory_entropy_open();
  factory_record_status_t status = factory_record_ensure(of, record);
  if (bracket)
    factory_entropy_close();
  return status;
}

/* ---- Cases ---- */
static void reference_verifier(void) {
  /* CHIP_DEVICE_CONFIG_USE_TEST_SPAKE2P_VERIFIER of the pinned connectedhomeip: passcode
   * 20202021, salt "SPAKE2P Key Salt", 1000 iterations. Published test values, not a unit's. */
  static const char expected[] =
      "uWFwqugDNGiEck/po7KHwwMwwqZgN10XuyBajPGuyzUEV/iree4lOrao5GuwnlQ65CJzbeUB49s31EH+NEkg0JVI"
      "5MGCQGMMT/SRPFNRODm3wH/MBiehuFc6FJ/NH6Rmzw==";
  uint8_t verifier[FACTORY_RECORD_VERIFIER_BYTES];
  char text[160];
  entropy_reset(0);
  assert(factory_record_compute_verifier(20202021, (const uint8_t *)"SPAKE2P Key Salt", 16, 1000,
                                         verifier));
  assert(EVP_EncodeBlock((uint8_t *)text, verifier, sizeof(verifier)) == 132);
  assert(!strcmp(text, expected));
}

static void first_start_and_later_starts(void) {
  factory_record_t record, again, read;
  fresh(1);
  assert(!factory_record_read(&read) && zero(&read) && fake_nvs_writes() == 0);
  assert(start(&instance, &record) == FACTORY_RECORD_CREATED);
  check_valid(&record);
  check_provider_keys(&record);
  /* 4 + 2 + 32 + 16 bytes when the first passcode draw is valid. */
  assert(entropy.opens == 1 && entropy.closes == 1 && !entropy.open && verifier_calls == 1);
  assert(entropy.bytes >= 54 && (entropy.bytes - 54) % 4 == 0);
  unsigned writes = fake_nvs_writes(), fills = entropy.fills;
  assert(writes == 13);
  /* Later starts: the same record, nothing drawn, nothing computed, nothing written. */
  for (int later = 0; later < 3; ++later) {
    assert(start(&instance, &again) == FACTORY_RECORD_READY);
    assert(same(&record, &again));
    assert(factory_record_read(&read) && same(&record, &read));
  }
  assert(fake_nvs_writes() == writes && entropy.fills == fills && verifier_calls == 1);
  assert(start(&instance, NULL) == FACTORY_RECORD_READY);
  /* The onboarding payload of the record. */
  onboarding_fields_t fields = {instance.vendor_id, instance.product_id, 0,
                                ONBOARDING_DISCOVERY_BLE | ONBOARDING_DISCOVERY_ON_NETWORK,
                                record.discriminator, record.passcode};
  char qr[ONBOARDING_QR_SIZE], manual[ONBOARDING_MANUAL_SIZE];
  assert(onboarding_qr(&fields, qr) && onboarding_manual(&fields, manual) && strlen(manual) == 11);
}

static void deterministic_under_an_injected_source(void) {
  factory_record_t first, second, other;
  fresh(42);
  assert(start(&instance, &first) == FACTORY_RECORD_CREATED);
  fresh(42);
  assert(start(&instance, &second) == FACTORY_RECORD_CREATED);
  fresh(43);
  assert(start(&instance, &other) == FACTORY_RECORD_CREATED);
  assert(same(&first, &second) && !same(&first, &other));
  assert(first.passcode != other.passcode && memcmp(first.salt, other.salt, sizeof(first.salt)));
  /* Ranges over many draws: every record is valid, and both halves of each range occur. */
  bool low_code = false, high_code = false, low_discriminator = false, high_discriminator = false;
  for (uint64_t seed = 100; seed < 164; ++seed) {
    fresh(seed);
    assert(start(&instance, &other) == FACTORY_RECORD_CREATED);
    assert(onboarding_passcode_valid(other.passcode) && other.discriminator <= 4095);
    low_code |= other.passcode < 50000000;
    high_code |= other.passcode >= 50000000;
    low_discriminator |= other.discriminator < 2048;
    high_discriminator |= other.discriminator >= 2048;
  }
  assert(low_code && high_code && low_discriminator && high_discriminator);
}

static void excluded_passcodes_are_drawn_again(void) {
  /* 27 bits are kept of each draw: values above the largest passcode occur and are rejected
   * like the excluded ones. */
  static const uint32_t rejected[] = {0,        11111111,  22222222,          33333333,
                                      44444444, 55555555,  66666666,          77777777,
                                      88888888, 99999999,  12345678,          87654321,
                                      99999999, 100000000, 0x7FFFFFF,         0x80000000u,
                                      0xF8000000u /* 0 after masking */};
  size_t count = sizeof(rejected) / sizeof(rejected[0]);
  factory_record_t record;
  fresh(7);
  memcpy(entropy.forced, rejected, sizeof(rejected));
  entropy.forced[count] = 0xF8000000u | 2048u; /* the upper five bits are not part of it */
  entropy.forced_count = (unsigned)count + 1;
  assert(start(&instance, &record) == FACTORY_RECORD_CREATED);
  assert(record.passcode == 2048 && entropy.forced_used == count + 1);
  assert(entropy.bytes == 4 * (count + 1) + 2 + 32 + 16);
  check_valid(&record);
  /* A source that never yields a valid passcode ends the attempt; nothing is stored. */
  fresh(7);
  entropy.stuck = true;
  assert(start(&instance, &record) == FACTORY_RECORD_ENTROPY && zero(&record));
  assert(entropy.fills == 64 && fake_nvs_writes() == 0 && verifier_calls == 0);
  assert(entropy.opens == 1 && entropy.closes == 1);
}

static void no_entropy_no_record(void) {
  factory_record_t record;
  /* The bracket does not open (on the unit: the radio is already initialised). */
  fresh(3);
  entropy.refuse = true;
  assert(start(&instance, &record) == FACTORY_RECORD_ENTROPY && zero(&record));
  assert(entropy.bytes == 0 && fake_nvs_writes() == 0 && verifier_calls == 0);
  /* Any draw fails: passcode, discriminator, salt, unique id. */
  for (int failing = 0; failing < 4; ++failing) {
    fresh(3);
    entropy.forced[0] = 2048;
    entropy.forced_count = 1;
    entropy.fail_fill_at = failing;
    assert(start(&instance, &record) == FACTORY_RECORD_ENTROPY && zero(&record));
    assert(fake_nvs_writes() == 0 && verifier_calls == 0 && !entropy.open && entropy.closes == 1);
    assert(!fake_nvs_find(label, NAMESPACE, FACTORY_RECORD_KEY));
  }
  /* The next start, with a working source, creates the record. */
  entropy_reset(3);
  assert(start(&instance, &record) == FACTORY_RECORD_CREATED);
  /* The verifier cannot be computed. */
  fresh(3);
  verifier_fails = true;
  assert(start(&instance, &record) == FACTORY_RECORD_VERIFIER && zero(&record));
  assert(fake_nvs_writes() == 0);
}

static void power_cut_at_every_write(void) {
  factory_record_t reference, record, sealed;
  fresh(11);
  assert(start(&instance, &reference) == FACTORY_RECORD_CREATED);
  int writes = (int)fake_nvs_writes();
  for (int at = 0; at < writes; ++at) {
    fresh(11);
    fake_nvs_cut_after(at);
    assert(start(&instance, &record) == FACTORY_RECORD_STORAGE && zero(&record));
    assert(fake_nvs_dead() && (int)fake_nvs_writes() == at && !entropy.open);
    fake_nvs_power_on();
    /* No record, or a complete one: never a seal that does not read. */
    const fake_nvs_entry_t *seal = fake_nvs_find(label, NAMESPACE, FACTORY_RECORD_KEY);
    bool complete = factory_record_read(&sealed);
    assert(complete == (seal != NULL) && complete == (at > 0));
    if (complete)
      assert(same(&sealed, &reference));
    else
      assert(fake_nvs_count(label, NAMESPACE) == 0);
    /* The next start: a complete seal is kept and its copies are finished, without a draw;
     * otherwise a record is drawn. With another seed, so that a new draw would show. */
    entropy_reset(12);
    unsigned calls = verifier_calls;
    factory_record_status_t status = start(&instance, &record);
    if (complete) {
      assert(status == FACTORY_RECORD_READY && same(&record, &reference));
      assert(entropy.fills == 0 && verifier_calls == calls);
    } else {
      assert(status == FACTORY_RECORD_CREATED && !same(&record, &reference));
    }
    check_provider_keys(&record);
    unsigned settled = fake_nvs_writes();
    assert(start(&instance, &sealed) == FACTORY_RECORD_READY);
    assert(same(&record, &sealed) && fake_nvs_writes() == settled);
  }
  /* A cut while copies of an existing record are repaired changes nothing about the record. */
  for (int at = 0; at < 3; ++at) {
    fresh(11);
    assert(start(&instance, &reference) == FACTORY_RECORD_CREATED);
    unsigned fills = entropy.fills;
    erase("verifier");
    erase("salt");
    fake_nvs_cut_after(at);
    factory_record_status_t status = start(&instance, &record);
    assert(status == (at < 2 ? FACTORY_RECORD_STORAGE : FACTORY_RECORD_READY));
    fake_nvs_power_on();
    assert(start(&instance, &record) == FACTORY_RECORD_READY);
    assert(same(&record, &reference) && entropy.fills == fills);
    check_provider_keys(&record);
  }
}

static void copies_follow_the_seal(void) {
  factory_record_t reference, record;
  fresh(21);
  assert(start(&instance, &reference) == FACTORY_RECORD_CREATED);
  unsigned fills = entropy.fills;
  /* Missing, of another type, or with another value: each is rewritten from the seal. */
  erase("verifier");
  erase("rd-id-uid");
  erase("vendor-name");
  put("discriminator", FAKE_NVS_STR, "17", 0);
  uint32_t wrong = 99999;
  put("iteration-count", FAKE_NVS_U32, &wrong, 0);
  put("salt", FAKE_NVS_STR, "AAAA", 0);
  put("serial-num", FAKE_NVS_BLOB, "\x01\x02", 2);
  put("product-id", FAKE_NVS_U32, &wrong, 0);
  put("hw-ver-str", FAKE_NVS_STR, "a string that is longer than the one the image supplies", 0);
  assert(start(&instance, &record) == FACTORY_RECORD_READY);
  assert(same(&record, &reference) && entropy.fills == fills && verifier_calls == 1);
  check_provider_keys(&record);
  /* A key of the namespace that is not the record's is left alone. */
  put("mfg-date", FAKE_NVS_STR, "2026-11-28", 0);
  assert(start(&instance, &record) == FACTORY_RECORD_READY);
  assert(fake_nvs_find(label, NAMESPACE, "mfg-date"));
  /* Another serial number (the image derives it from the unit) replaces the copy only. */
  factory_instance_t other = instance;
  other.serial_number = "FFEEDDCCBBAA";
  assert(start(&other, &record) == FACTORY_RECORD_READY);
  assert(same(&record, &reference));
  assert(!strcmp((const char *)fake_nvs_find(label, NAMESPACE, "serial-num")->data,
                 "FFEEDDCCBBAA"));
}

static void a_seal_that_exists_is_never_replaced(void) {
  factory_record_t reference, record;
  fresh(31);
  assert(start(&instance, &reference) == FACTORY_RECORD_CREATED);
  uint8_t good[164], seal[200];
  memcpy(good, fake_nvs_find(label, NAMESPACE, FACTORY_RECORD_KEY)->data, sizeof(good));
  struct {
    size_t size;
    int flip;         /* byte to change, or negative */
    bool recompute;   /* give the changed seal a right CRC */
    uint32_t passcode; /* nonzero: store this passcode, with a right CRC */
  } foreign[] = {
      {163, -1, false, 0},      {165, -1, false, 0},    {1, -1, false, 0},
      {164, 0, true, 0},        /* another magic */
      {164, 4, true, 0},        /* a format version this image does not know */
      {164, 20, false, 0},      /* damaged: the CRC no longer matches */
      {164, 163, false, 0},     /* a damaged CRC */
      {164, -1, true, 11111111}, /* a passcode the specification excludes */
      {164, -1, true, 0x7FFFFFF},
      {164, 10, true, 0},       /* discriminator above 4095: byte 10 is its high byte */
      {164, -1, true, 0},       /* the last case: the point marker of L, set below */
  };
  for (size_t i = 0; i < sizeof(foreign) / sizeof(foreign[0]); ++i) {
    memset(seal, 0xA5, sizeof(seal));
    memcpy(seal, good, sizeof(good));
    if (foreign[i].flip >= 0)
      seal[foreign[i].flip] ^= 0xF0;
    if (i == sizeof(foreign) / sizeof(foreign[0]) - 1)
      seal[5 + 4 + 2 + 4 + 32 + 32] = 0x02; /* L is not an uncompressed point */
    if (foreign[i].passcode)
      for (unsigned b = 0; b < 4; ++b)
        seal[5 + b] = (uint8_t)(foreign[i].passcode >> (8 * b));
    if (foreign[i].recompute && foreign[i].size == 164)
      reseal(seal, 164);
    put(FACTORY_RECORD_KEY, FAKE_NVS_BLOB, seal, foreign[i].size);
    unsigned writes = fake_nvs_writes();
    entropy_reset(32);
    assert(start(&instance, &record) == FACTORY_RECORD_FOREIGN && zero(&record));
    assert(!factory_record_read(&record) && zero(&record));
    /* Kept as it is: no draw, no write, the bytes untouched. */
    assert(entropy.fills == 0 && fake_nvs_writes() == writes);
    const fake_nvs_entry_t *kept = fake_nvs_find(label, NAMESPACE, FACTORY_RECORD_KEY);
    assert(kept && kept->size == foreign[i].size && !memcmp(kept->data, seal, kept->size));
  }
  /* The same holds for a key of another type, which reads as a storage error. */
  put(FACTORY_RECORD_KEY, FAKE_NVS_STR, "text", 0);
  unsigned writes = fake_nvs_writes();
  assert(start(&instance, &record) == FACTORY_RECORD_STORAGE);
  assert(entropy.fills == 0 && fake_nvs_writes() == writes);
  /* Storage that cannot be read is not "no record". */
  put(FACTORY_RECORD_KEY, FAKE_NVS_BLOB, good, sizeof(good));
  writes = fake_nvs_writes();
  fake_nvs_fail_reads(true);
  assert(start(&instance, &record) == FACTORY_RECORD_STORAGE && zero(&record));
  assert(!factory_record_read(&record));
  fake_nvs_fail_reads(false);
  assert(entropy.fills == 0 && fake_nvs_writes() == writes);
  assert(start(&instance, &record) == FACTORY_RECORD_READY);
  assert(same(&record, &reference));
}

static void a_write_that_does_not_read_back(void) {
  factory_record_t record;
  /* The seal: reported, removed again, and drawn anew at the next start. */
  fresh(41);
  fake_nvs_corrupt_write(0);
  assert(start(&instance, &record) == FACTORY_RECORD_STORAGE && zero(&record));
  assert(!fake_nvs_find(label, NAMESPACE, FACTORY_RECORD_KEY));
  assert(fake_nvs_count(label, NAMESPACE) == 0);
  assert(start(&instance, &record) == FACTORY_RECORD_CREATED);
  /* A copy: reported; the seal stays, and the next start repairs the copy. */
  for (int index = 1; index < 13; ++index) {
    factory_record_t again;
    fresh(41);
    fake_nvs_corrupt_write(index);
    assert(start(&instance, &record) == FACTORY_RECORD_STORAGE);
    entropy_reset(42);
    assert(start(&instance, &again) == FACTORY_RECORD_READY);
    assert(entropy.fills == 0);
    check_provider_keys(&again);
  }
}

/* What ConfigurationManagerImpl::DoFactoryReset() of the pinned, patched connectedhomeip erases
 * (docs/STORAGE_MAP.md): the namespaces chip-config, chip-counters and CHIP_KVS, each in the
 * partition of its role. The record is in none of them. */
static void a_factory_reset_leaves_the_record(void) {
  static const struct {
    storage_role_t role;
    const char *name;
  } erased[] = {{STORAGE_MATTER_CONFIG, "chip-config"},
                {STORAGE_MATTER_COUNTERS, "chip-counters"},
                {STORAGE_MATTER_KVS, "CHIP_KVS"}};
  factory_record_t reference, record;
  nvs_handle_t handle;
  fresh(51);
  assert(start(&instance, &reference) == FACTORY_RECORD_CREATED);
  for (size_t i = 0; i < 3; ++i) {
    const char *partition = storage_map_nvs_label(erased[i].role);
    assert(partition && (strcmp(partition, label) || strcmp(erased[i].name, NAMESPACE)));
    assert(nvs_open_from_partition(partition, erased[i].name, NVS_READWRITE, &handle) == ESP_OK);
    assert(nvs_set_blob(handle, "f/1/n", "fabric", 6) == ESP_OK);
    nvs_close(handle);
  }
  unsigned before = fake_nvs_writes();
  for (size_t i = 0; i < 3; ++i) {
    assert(nvs_open_from_partition(storage_map_nvs_label(erased[i].role), erased[i].name,
                                   NVS_READWRITE, &handle) == ESP_OK);
    assert(nvs_erase_all(handle) == ESP_OK);
    nvs_close(handle);
    assert(fake_nvs_count(storage_map_nvs_label(erased[i].role), erased[i].name) == 0);
  }
  assert(fake_nvs_writes() == before + 3);
  entropy_reset(52);
  assert(start(&instance, &record) == FACTORY_RECORD_READY);
  assert(same(&record, &reference) && entropy.fills == 0 && fake_nvs_writes() == before + 3);
  check_provider_keys(&record);
}

/* factory_record_start(): the bracket, the record, then the caller's check, in that order. */
static struct {
  unsigned calls;
  bool result, bracket_open, record_present;
} self_check_seen;
static bool self_check(void) {
  ++self_check_seen.calls;
  self_check_seen.bracket_open = entropy.open;
  self_check_seen.record_present = fake_nvs_find(label, NAMESPACE, "verifier") != NULL;
  return self_check_seen.result;
}
static void the_start_step(void) {
  factory_record_t record, read;
  /* First start: the record is drawn and the check runs, both with the source switched on. */
  fresh(71);
  memset(&self_check_seen, 0, sizeof(self_check_seen));
  self_check_seen.result = true;
  assert(factory_record_start(&instance, self_check) == FACTORY_RECORD_CREATED);
  assert(self_check_seen.calls == 1 && self_check_seen.bracket_open &&
         self_check_seen.record_present);
  assert(entropy.opens == 1 && entropy.closes == 1 && !entropy.open && verifier_calls == 1);
  assert(factory_record_read(&record));
  check_provider_keys(&record);
  /* Later starts: no draw, the check again inside a bracket. */
  unsigned fills = entropy.fills;
  assert(factory_record_start(&instance, self_check) == FACTORY_RECORD_READY);
  assert(self_check_seen.calls == 2 && self_check_seen.bracket_open && entropy.fills == fills);
  assert(entropy.opens == 2 && entropy.closes == 2 && !entropy.open);
  assert(factory_record_start(&instance, NULL) == FACTORY_RECORD_READY);
  /* The check fails: reported, bracket closed, record kept. */
  self_check_seen.result = false;
  assert(factory_record_start(&instance, self_check) == FACTORY_RECORD_SELF_CHECK);
  assert(!entropy.open && factory_record_read(&read) && same(&read, &record));
  /* The bracket does not open (the radio is up): an existing record still starts, and the
   * check runs without it. */
  self_check_seen.result = true;
  entropy.refuse = true;
  assert(factory_record_start(&instance, self_check) == FACTORY_RECORD_READY);
  assert(!self_check_seen.bracket_open && entropy.fills == fills);
  /* Without a record nothing is drawn outside a bracket, and the check is not reached. */
  fresh(71);
  memset(&self_check_seen, 0, sizeof(self_check_seen));
  entropy.refuse = true;
  assert(factory_record_start(&instance, self_check) == FACTORY_RECORD_ENTROPY);
  assert(self_check_seen.calls == 0 && fake_nvs_writes() == 0 && verifier_calls == 0);
  assert(factory_record_ensure(&instance, &record) == FACTORY_RECORD_ENTROPY && zero(&record));
  assert(fake_nvs_writes() == 0 && entropy.bytes == 0);
  /* No check for a record that is not usable. */
  fresh(71);
  put(FACTORY_RECORD_KEY, FAKE_NVS_BLOB, "foreign", 7);
  assert(factory_record_start(&instance, self_check) == FACTORY_RECORD_FOREIGN);
  assert(self_check_seen.calls == 0 && !entropy.open && entropy.fills == 0);
}

/* ---- Replacing the record on the owner's request (docs/FACTORY_DATA.md) ---- */
static uint32_t asked_crc(void) {
  const fake_nvs_entry_t *mark = fake_nvs_find(label, NAMESPACE, FACTORY_RECORD_RENEW_KEY);
  uint32_t value = 0;
  assert(mark && mark->type == FAKE_NVS_U32 && mark->size == 4);
  memcpy(&value, mark->data, 4);
  return value;
}
static uint32_t seal_crc(void) {
  const fake_nvs_entry_t *seal = fake_nvs_find(label, NAMESPACE, FACTORY_RECORD_KEY);
  assert(seal && seal->size == 164);
  return crc32(seal->data, 160);
}
/* No instant without one complete seal: the record's key, or the candidate when that is gone. */
static bool one_seal_in_force(void) {
  factory_record_t record;
  const fake_nvs_entry_t *next = fake_nvs_find(label, NAMESPACE, FACTORY_RECORD_NEXT_KEY);
  if (fake_nvs_find(label, NAMESPACE, FACTORY_RECORD_KEY))
    return factory_record_read(&record);
  return next && next->type == FAKE_NVS_BLOB && next->size == 164;
}
static void renewal(void) {
  factory_record_t old, renewed, again, read;
  fresh(81);
  /* Nothing to renew without a record, or with one this image does not understand. */
  assert(!factory_record_request_renewal() && fake_nvs_writes() == 0);
  assert(start(&instance, &old) == FACTORY_RECORD_CREATED);
  unsigned writes = fake_nvs_writes(), fills = entropy.fills, calls = verifier_calls;
  /* The request draws nothing and writes one value: the CRC of the seal it is about. */
  assert(factory_record_request_renewal());
  assert(fake_nvs_writes() == writes + 1 && entropy.fills == fills && verifier_calls == calls);
  assert(asked_crc() == seal_crc());
  assert(factory_record_read(&read) && same(&read, &old)); /* in force until the restart */
  /* Asked twice: the same request. */
  assert(factory_record_request_renewal() && asked_crc() == seal_crc());
  /* The next start draws, inside its bracket, and the new record takes the place of the old. */
  assert(start(&instance, &renewed) == FACTORY_RECORD_CREATED);
  assert(entropy.fills > fills && verifier_calls == calls + 1 && !entropy.open);
  assert(!same(&renewed, &old));
  check_valid(&renewed);
  check_provider_keys(&renewed); /* the copies follow, and nothing else is left behind */
  assert(!fake_nvs_find(label, NAMESPACE, FACTORY_RECORD_NEXT_KEY) &&
         !fake_nvs_find(label, NAMESPACE, FACTORY_RECORD_RENEW_KEY));
  assert(factory_record_read(&read) && same(&read, &renewed));
  /* Once: later starts keep it and write nothing. */
  writes = fake_nvs_writes();
  fills = entropy.fills;
  assert(start(&instance, &again) == FACTORY_RECORD_READY && same(&again, &renewed));
  assert(fake_nvs_writes() == writes && entropy.fills == fills);
  /* Without entropy at the start: the record stays as it is, Matter starts with it, and the
   * request waits for the next start. */
  assert(factory_record_request_renewal());
  writes = fake_nvs_writes();
  entropy.refuse = true;
  assert(start(&instance, &again) == FACTORY_RECORD_READY && same(&again, &renewed));
  assert(fake_nvs_writes() == writes && asked_crc() == seal_crc());
  entropy.refuse = false;
  verifier_fails = true; /* the same when the verifier cannot be computed */
  assert(start(&instance, &again) == FACTORY_RECORD_READY && same(&again, &renewed));
  assert(fake_nvs_writes() == writes);
  verifier_fails = false;
  assert(start(&instance, &again) == FACTORY_RECORD_CREATED && !same(&again, &renewed));
  /* A request about a seal that is no longer in force is dropped, without a draw. */
  put(FACTORY_RECORD_RENEW_KEY, FAKE_NVS_U32, &(uint32_t){seal_crc() ^ 1}, 0);
  fills = entropy.fills;
  assert(start(&instance, &renewed) == FACTORY_RECORD_READY && same(&renewed, &again));
  assert(entropy.fills == fills && !fake_nvs_find(label, NAMESPACE, FACTORY_RECORD_RENEW_KEY));
  /* A candidate without a request (torn, or left by an earlier image) is removed. */
  put(FACTORY_RECORD_NEXT_KEY, FAKE_NVS_BLOB, "torn", 4);
  assert(start(&instance, &renewed) == FACTORY_RECORD_READY && same(&renewed, &again));
  assert(entropy.fills == fills && !fake_nvs_find(label, NAMESPACE, FACTORY_RECORD_NEXT_KEY));
  /* The request is refused when it cannot be stored or the seal cannot be read; then nothing
   * changes at the next start. */
  fake_nvs_corrupt_write(0);
  assert(!factory_record_request_renewal());
  fake_nvs_corrupt_write(-1);
  erase(FACTORY_RECORD_RENEW_KEY);
  fake_nvs_fail_reads(true);
  assert(!factory_record_request_renewal());
  fake_nvs_fail_reads(false);
  assert(start(&instance, &renewed) == FACTORY_RECORD_READY && same(&renewed, &again));
  /* A seal this image does not understand is never replaced, asked or not. */
  uint8_t foreign[164];
  memcpy(foreign, fake_nvs_find(label, NAMESPACE, FACTORY_RECORD_KEY)->data, sizeof(foreign));
  foreign[4] = 9; /* another format version */
  reseal(foreign, sizeof(foreign));
  put(FACTORY_RECORD_KEY, FAKE_NVS_BLOB, foreign, sizeof(foreign));
  assert(!factory_record_request_renewal());
  put(FACTORY_RECORD_RENEW_KEY, FAKE_NVS_U32, &(uint32_t){crc32(foreign, 160)}, 0);
  writes = fake_nvs_writes();
  assert(start(&instance, &renewed) == FACTORY_RECORD_FOREIGN);
  assert(fake_nvs_writes() == writes && entropy.fills == fills);
  assert(!memcmp(fake_nvs_find(label, NAMESPACE, FACTORY_RECORD_KEY)->data, foreign, 164));
}

/* A power cut before every write of a renewal: never without a complete seal, never two in force,
 * and the next start completes it, with the values already drawn when they reached flash. */
static void renewal_with_a_power_cut_at_every_write(void) {
  factory_record_t old, reference, record, read;
  fresh(91);
  assert(start(&instance, &old) == FACTORY_RECORD_CREATED);
  assert(factory_record_request_renewal());
  unsigned before = fake_nvs_writes();
  entropy_reset(92);
  assert(start(&instance, &reference) == FACTORY_RECORD_CREATED && !same(&reference, &old));
  int writes = (int)(fake_nvs_writes() - before);
  assert(writes >= 5);
  for (int at = 0; at < writes; ++at) {
    for (int bracket = 0; bracket < 2; ++bracket) {
      fresh(91);
      assert(start(&instance, &old) == FACTORY_RECORD_CREATED);
      assert(factory_record_request_renewal());
      entropy_reset(92);
      fake_nvs_cut_after(at);
      (void)start(&instance, &record);
      assert(fake_nvs_dead());
      fake_nvs_power_on();
      assert(one_seal_in_force());
      bool drawn = fake_nvs_find(label, NAMESPACE, FACTORY_RECORD_NEXT_KEY) ||
                   !factory_record_read(&read) || same(&read, &reference);
      /* The next start, with another seed and with or without a bracket. */
      entropy_reset(93);
      entropy.refuse = bracket == 1;
      factory_record_status_t status = start(&instance, &record);
      assert(status == FACTORY_RECORD_READY || status == FACTORY_RECORD_CREATED);
      if (drawn) {
        /* What reached flash is used: no second draw. */
        assert(same(&record, &reference) && entropy.fills == 0);
      } else if (bracket) {
        assert(status == FACTORY_RECORD_READY && same(&record, &old));
        assert(asked_crc() == seal_crc()); /* still asked */
        continue;
      } else {
        assert(status == FACTORY_RECORD_CREATED && !same(&record, &old) &&
               !same(&record, &reference));
      }
      check_valid(&record);
      check_provider_keys(&record); /* one seal, no candidate, no request */
      assert(factory_record_read(&read) && same(&read, &record));
    }
  }
  /* The request itself, cut: asked, or not asked; the record is the same. */
  fresh(91);
  assert(start(&instance, &old) == FACTORY_RECORD_CREATED);
  fake_nvs_cut_after(0);
  assert(!factory_record_request_renewal());
  fake_nvs_power_on();
  assert(start(&instance, &record) == FACTORY_RECORD_READY && same(&record, &old));
}

static void arguments(void) {
  factory_record_t record;
  factory_instance_t bad = instance;
  fresh(61);
  assert(start(NULL, &record) == FACTORY_RECORD_ARGUMENT);
  bad.vendor_name = NULL;
  assert(start(&bad, &record) == FACTORY_RECORD_ARGUMENT);
  bad = instance;
  bad.product_name = NULL;
  assert(start(&bad, &record) == FACTORY_RECORD_ARGUMENT);
  bad = instance;
  bad.hardware_version_string = NULL;
  assert(start(&bad, &record) == FACTORY_RECORD_ARGUMENT);
  bad = instance;
  bad.serial_number = NULL;
  assert(start(&bad, &record) == FACTORY_RECORD_ARGUMENT);
  bad.serial_number = "123456789012345678901234567890123"; /* 33 characters */
  assert(start(&bad, &record) == FACTORY_RECORD_ARGUMENT);
  assert(!factory_record_read(NULL));
  assert(fake_nvs_writes() == 0 && entropy.fills == 0);
  assert(!usable(FACTORY_RECORD_FOREIGN) && usable(FACTORY_RECORD_CREATED));
}

int main(void) {
  /* The storage map: the record is in the registered range, Matter's storage is not. */
  label = storage_map_nvs_label(STORAGE_FACTORY);
  assert(label && !strcmp(label, "devrec"));
  assert(strcmp(storage_map_nvs_label(STORAGE_MATTER_KVS), label));
  reference_verifier();
  first_start_and_later_starts();
  deterministic_under_an_injected_source();
  excluded_passcodes_are_drawn_again();
  no_entropy_no_record();
  power_cut_at_every_write();
  copies_follow_the_seal();
  a_seal_that_exists_is_never_replaced();
  a_write_that_does_not_read_back();
  a_factory_reset_leaves_the_record();
  the_start_step();
  renewal();
  renewal_with_a_power_cut_at_every_write();
  arguments();
  puts("factory record tests passed");
  return 0;
}
