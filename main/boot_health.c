/* The boot health check: binds the state machine of
 * main/boot_health_core.c to the unit. Nothing here relies on the bootloader beyond one rule: it
 * starts the application slot named by the otadata entry with the highest valid sequence number.
 * docs/BOOT_HEALTH.md. */
#include "boot_health.h"
#include "boot_health_core.h"
#include "image_family.h"
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
#define RVC_SIGNED_ROLLBACK 1
#include "rvc_stock.h"
#ifndef MIOT_HOST_TEST
#include "esp_image_format.h"
#endif
#else
#define RVC_SIGNED_ROLLBACK 0
#endif
#ifdef MIOT_HOST_TEST
#include "tests/support/boot_health_platform.h"
#else
#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "psa/crypto.h"
#endif
#include <string.h>

static const char *const TAG = "boot_health";
static const char *const NAMESPACE = "boot_health";
static const char *const KEY = "state";
/* The identifier (BOOT_HEALTH_ID_BYTES at BOOT_IMAGE_ID_OFFSET) of the image that was in the
 * other slot at the first start of this project's firmware: the manufacturer's. */
#if !RVC_SIGNED_ROLLBACK
static const char *const STOCK_KEY = "stock";
#endif

/* Survives every reset except a loss of power. Not initialised by the start-up code. */
RTC_NOINIT_ATTR static boot_health_rtc_t retained;
static boot_health_t health;
static uint8_t missing = BOOT_HEALTH_LOCAL; /* what the last second of the trial found */
#ifdef MIOT_HOST_TEST
void *boot_health_test_retained(size_t *size) {
  *size = sizeof(retained);
  return &retained;
}
#endif

/* The application slot that is not running: where the previous application is. */
static const esp_partition_t *previous_slot(void) {
  const esp_partition_t *running = esp_ota_get_running_partition();
  if (!running)
    return NULL;
  const esp_partition_t *other = esp_ota_get_next_update_partition(NULL);
  return other && other != running && other->address != running->address ? other : NULL;
}

static bool load(void *context, uint8_t *bytes) {
  (void)context;
  nvs_handle_t handle;
  if (nvs_open(NAMESPACE, NVS_READONLY, &handle) != ESP_OK)
    return false;
  size_t size = BOOT_HEALTH_RECORD_BYTES;
  bool ok = nvs_get_blob(handle, KEY, bytes, &size) == ESP_OK && size == BOOT_HEALTH_RECORD_BYTES;
  nvs_close(handle);
  return ok;
}

static bool store(void *context, const uint8_t *bytes) {
  (void)context;
  nvs_handle_t handle;
  if (nvs_open(NAMESPACE, NVS_READWRITE, &handle) != ESP_OK)
    return false;
  bool ok = nvs_set_blob(handle, KEY, bytes, BOOT_HEALTH_RECORD_BYTES) == ESP_OK &&
            nvs_commit(handle) == ESP_OK;
  nvs_close(handle);
  return ok;
}

#if RVC_SIGNED_ROLLBACK
// RVC accepts only the same ESP32 project, verified by the SDK with the
// update signing key. Neither a bench image nor a foreign project qualifies.
static bool matching_slot(const esp_partition_t *slot, bool require_distinct) {
  esp_app_desc_t candidate;
  return slot && slot->type == ESP_PARTITION_TYPE_APP &&
         slot->subtype >= ESP_PARTITION_SUBTYPE_APP_OTA_MIN &&
         slot->subtype < ESP_PARTITION_SUBTYPE_APP_OTA_MAX &&
         esp_ota_get_partition_description(slot, &candidate) == ESP_OK &&
         candidate.magic_word == ESP_APP_DESC_MAGIC_WORD &&
         memchr(candidate.project_name, 0, sizeof(candidate.project_name)) &&
         !strncmp(candidate.project_name, esp_app_get_description()->project_name,
                  sizeof(candidate.project_name)) &&
         (!require_distinct ||
          memcmp(candidate.app_elf_sha256, esp_app_get_description()->app_elf_sha256,
                 sizeof(candidate.app_elf_sha256)));
}
// A known OEM application can be replaced by a signed Matter update.
// It is never a candidate for automatic rollback to this project.
static bool known_stock(const esp_partition_t *slot) {
  if (slot->size < RVC_STOCK_SIZE)
    return false;
  uint8_t bytes[512], digest[32];
  size_t length = 0;
  psa_hash_operation_t sha = psa_hash_operation_init();
  bool ok =
      psa_crypto_init() == PSA_SUCCESS && psa_hash_setup(&sha, PSA_ALG_SHA_256) == PSA_SUCCESS;
  for (size_t offset = 0; ok && offset < RVC_STOCK_SIZE; offset += sizeof(bytes)) {
    size_t n = RVC_STOCK_SIZE - offset;
    if (n > sizeof(bytes))
      n = sizeof(bytes);
    ok = esp_partition_read(slot, offset, bytes, n) == ESP_OK &&
         psa_hash_update(&sha, bytes, n) == PSA_SUCCESS;
    if ((offset + n) % (128 * 1024) == 0)
      vTaskDelay(1);
  }
  ok = ok && psa_hash_finish(&sha, digest, sizeof(digest), &length) == PSA_SUCCESS &&
       length == sizeof(digest) && !memcmp(digest, rvc_stock_sha256, sizeof(digest));
  psa_hash_abort(&sha);
  return ok;
}

static bool verified_slot(const esp_partition_t *slot, bool require_distinct) {
  if (!matching_slot(slot, require_distinct))
    return false;
  const esp_partition_pos_t position = {.offset = slot->address, .size = slot->size};
  esp_image_metadata_t metadata;
  return esp_image_verify(ESP_IMAGE_VERIFY_SILENT, &position, &metadata) == ESP_OK;
}

// Only the automatic fallback must differ. A second copy of this unconfirmed
// build would reset its own trial count every time the application swaps slots.
static bool previous_bootable(void *context) {
  (void)context;
  return verified_slot(previous_slot(), true);
}
#else
typedef struct {
  const esp_partition_t *slot;
  psa_hash_operation_t sha;
  unsigned reads;
  bool failed;
} image_t;

static bool image_read(void *context, uint32_t offset, void *data, size_t size) {
  image_t *image = (image_t *)context;
  /* Hashing a whole slot takes about a second: let the other tasks run meanwhile. */
  if (++image->reads % 512 == 0)
    vTaskDelay(1);
  if (esp_partition_read(image->slot, offset, data, size) == ESP_OK)
    return true;
  image->failed = true; /* an error of the flash read, not a verdict on the image */
  return false;
}
static void image_hash_start(void *context) {
  image_t *image = (image_t *)context;
  image->failed = psa_crypto_init() != PSA_SUCCESS ||
                  psa_hash_setup(&image->sha, PSA_ALG_SHA_256) != PSA_SUCCESS;
}
static void image_hash_update(void *context, const void *data, size_t size) {
  image_t *image = (image_t *)context;
  image->failed = image->failed || psa_hash_update(&image->sha, data, size) != PSA_SUCCESS;
}
static void image_hash_finish(void *context, uint8_t *digest) {
  image_t *image = (image_t *)context;
  size_t length = 0;
  image->failed = image->failed ||
                  psa_hash_finish(&image->sha, digest, 32, &length) != PSA_SUCCESS || length != 32;
}

static bool previous_bootable(void *context) {
  (void)context;
  const esp_partition_t *slot = previous_slot();
  if (!slot)
    return false;
  /* A read or hash error is not an answer: it is asked again, so that one transient error
   * does not take the way back away for this start. Only a check that ran to its end and
   * found no image says there is none. */
  bool ok = false, failed = true;
  for (unsigned attempt = 0; attempt < 3 && failed; ++attempt) {
    image_t image = {.slot = slot};
    const boot_image_reader_t reader = {&image, image_read, image_hash_start, image_hash_update,
                                        image_hash_finish};
    image.sha = psa_hash_operation_init();
    ok = boot_image_bootable(&reader, slot->size) && !image.failed;
    failed = image.failed;
    psa_hash_abort(&image.sha);
  }
  if (failed)
    ESP_LOGE(TAG, "Previous slot unreadable 3x: no way back");
  else if (!ok)
    /* A warning: a one-slot table or an empty other slot is a normal state, not a fault. */
    ESP_LOGW(TAG, "The previous slot holds no bootable image: staying");
  return ok;
}
#endif

static bool previous_is(void *context, const uint8_t *id) {
  (void)context;
  uint8_t found[BOOT_HEALTH_ID_BYTES];
  const esp_partition_t *slot = previous_slot();
  return slot && esp_partition_read(slot, BOOT_IMAGE_ID_OFFSET, found, sizeof(found)) == ESP_OK &&
         !memcmp(found, id, sizeof(found));
}

#if RVC_SIGNED_ROLLBACK
static bool select_previous(void *context) {
  (void)context;
  const esp_partition_t *target = previous_slot();
  // esp_ota_set_boot_partition verifies the signature again before selecting.
  if (!matching_slot(target, false) || esp_ota_set_boot_partition(target) != ESP_OK)
    return false;
  const esp_partition_t *readback = esp_ota_get_boot_partition();
  return readback && readback->address == target->address;
}
#else
static bool foreign_slot(uint8_t *id, char *version) {
  char project[32];
  const esp_partition_t *slot = previous_slot();
  bool read =
      slot && esp_partition_read(slot, BOOT_IMAGE_VERSION_OFFSET, version, 32) == ESP_OK &&
      esp_partition_read(slot, BOOT_IMAGE_PROJECT_OFFSET, project, sizeof(project)) == ESP_OK &&
      esp_partition_read(slot, BOOT_IMAGE_ID_OFFSET, id, BOOT_HEALTH_ID_BYTES) == ESP_OK;
  return read && !image_family(project, esp_app_get_description()->project_name);
}

static bool stock_recorded(uint8_t *id) {
  nvs_handle_t handle;
  size_t size = BOOT_HEALTH_ID_BYTES;
  if (nvs_open(NAMESPACE, NVS_READONLY, &handle) != ESP_OK)
    return false;
  bool ok = nvs_get_blob(handle, STOCK_KEY, id, &size) == ESP_OK && size == BOOT_HEALTH_ID_BYTES;
  nvs_close(handle);
  return ok;
}

/* At a start on trial of an image that nothing confirmed yet (the first installation), the
 * other slot holds what the unit ran before: recorded once, if it is another project's
 * bootable image. */
static void remember_stock(void) {
  uint8_t id[BOOT_HEALTH_ID_BYTES], recorded[BOOT_HEALTH_ID_BYTES];
  char version[33] = {0};
  nvs_handle_t handle;
  static const uint8_t none[BOOT_HEALTH_ID_BYTES] = {0};
  if (!health.pending || memcmp(health.record.confirmed, none, sizeof(none)) ||
      stock_recorded(recorded) || !foreign_slot(id, version) || !previous_bootable(NULL) ||
      nvs_open(NAMESPACE, NVS_READWRITE, &handle) != ESP_OK)
    return;
  if (nvs_set_blob(handle, STOCK_KEY, id, sizeof(id)) != ESP_OK || nvs_commit(handle) != ESP_OK)
    ESP_LOGE(TAG, "Stock image not recorded");
  nvs_close(handle);
}

static bool read_entries(const esp_partition_t *otadata, uint8_t *first, uint8_t *second) {
  return esp_partition_read(otadata, 0, first, BOOT_OTADATA_ENTRY_BYTES) == ESP_OK &&
         esp_partition_read(otadata, otadata->erase_size, second, BOOT_OTADATA_ENTRY_BYTES) ==
             ESP_OK;
}

/* esp_ota_set_boot_partition() cannot do this: with signed updates it verifies the target with
 * this project's key, which the manufacturer's application does not carry. The sector that
 * holds the entry of the running slot is left alone, so a power cut leaves the old choice or
 * the new one, never none. */
static bool select_previous(void *context) {
  (void)context;
  uint8_t first[BOOT_OTADATA_ENTRY_BYTES], second[BOOT_OTADATA_ENTRY_BYTES];
  boot_otadata_plan_t plan;
  const esp_partition_t *running = esp_ota_get_running_partition();
  const esp_partition_t *target = previous_slot();
  const esp_partition_t *otadata =
      esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, NULL);
  unsigned slots = esp_ota_get_app_partition_count();
  if (!running || !target || !otadata || otadata->size < 2 * otadata->erase_size ||
      running->subtype < ESP_PARTITION_SUBTYPE_APP_OTA_MIN ||
      target->subtype < ESP_PARTITION_SUBTYPE_APP_OTA_MIN || !read_entries(otadata, first, second))
    return false;
  unsigned running_index = (unsigned)(running->subtype - ESP_PARTITION_SUBTYPE_APP_OTA_MIN);
  unsigned target_index = (unsigned)(target->subtype - ESP_PARTITION_SUBTYPE_APP_OTA_MIN);
  if (!boot_otadata_plan(first, second, slots, running_index, target_index, &plan))
    return false;
  if (esp_partition_erase_range(otadata, plan.sector * otadata->erase_size, otadata->erase_size) !=
          ESP_OK ||
      esp_partition_write(otadata, plan.sector * otadata->erase_size, plan.entry,
                          sizeof(plan.entry)) != ESP_OK)
    return false;
  if (!read_entries(otadata, first, second) ||
      boot_otadata_selected(first, second, slots) != (int)target_index) {
    ESP_LOGE(TAG, "Other slot not selected");
    return false;
  }
  ESP_LOGE(TAG, "Other slot selected for next start");
  return true;
}
#endif

/* A bootloader that tracks first boots (ESP-IDF's rollback) has put the entry of this slot in
 * the pending state and drops the image at the next reset unless it is told otherwise. The
 * manufacturer's bootloader may or may not be one; when the state is not there, nothing is
 * written. */
static bool acknowledge(void *context) {
  (void)context;
  esp_ota_img_states_t state;
  if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) != ESP_OK ||
      state != ESP_OTA_IMG_PENDING_VERIFY)
    return true;
  if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK &&
      esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
      state == ESP_OTA_IMG_VALID)
    return true;
  ESP_LOGE(TAG, "Image not marked valid; stays on trial");
  return false;
}

/* The check's own restarts say why, so a unit that is sent round its starts is not silent. */
static void restart(void *context) {
  (void)context;
  static const char *const checks[] = {"confirmation", "local", "network", "request"};
  const char *check = checks[health.missing <= BOOT_HEALTH_REQUEST ? health.missing : 0];
  if (health.back && health.missing == BOOT_HEALTH_NOTHING)
    ESP_LOGW(TAG, "Not healthy after %u starts: starting the other slot",
             (unsigned)BOOT_HEALTH_MAX_BOOTS);
  else if (health.back)
    ESP_LOGW(TAG, "Not healthy after %u starts (%s check missing): starting the other slot",
             (unsigned)BOOT_HEALTH_MAX_BOOTS, check);
  else
    ESP_LOGW(TAG, "Not healthy: %s check missing at start %u of %u; restarting", check,
             (unsigned)health.start, (unsigned)BOOT_HEALTH_MAX_BOOTS);
  esp_restart();
}

static const boot_health_port_t port = {
    NULL, load, store, previous_bootable, previous_is, select_previous, acknowledge, restart};

void boot_health_begin(void) {
  boot_health_core_begin(&health, &port, &retained, esp_app_get_description()->app_elf_sha256);
}

void boot_health_storage_ready(void) {
  boot_health_core_storage_ready(&health);
#if RVC_SIGNED_ROLLBACK
  // The SDK may mark the already confirmed image pending again after rollback.
  // Let the usual confirmation path retry if the bootloader could not be told.
  if (!health.pending && !acknowledge(NULL))
    health.pending = true;
#else
  remember_stock();
#endif
}

bool boot_health_pending(void) { return health.pending; }

bool boot_health_may_return(void) { return health.pending && !health.alone; }

bool boot_health_kept(void) { return health.pending && health.staying && !health.select_failed; }

bool boot_health_from_stock(void) {
#if RVC_SIGNED_ROLLBACK
  return false;
#else
  char project[32];
  const esp_partition_t *slot = previous_slot();
  return health.pending && health.record.boots <= 1 && slot &&
         esp_partition_read(slot, BOOT_IMAGE_PROJECT_OFFSET, project, sizeof(project)) == ESP_OK &&
         strncmp(project, "airpurifier_", 12); /* every purifier image of this project */
#endif
}

boot_health_wait_t boot_health_tick(const boot_health_evidence_t *evidence, unsigned seconds) {
  boot_health_wait_t now = boot_health_core_tick(&health, evidence, seconds);
  missing = (uint8_t)now;
  return now;
}

const char *boot_health_report(void) {
  /* Indexed by what is missing (boot_health_wait_t); NOTHING while the image is still on trial:
   * nothing is missing and the confirmation has not succeeded (the bootloader could not be told,
   * or the record could not be written and read back). */
  static const char *const names[] = {"trial-confirming", "trial-local",     "trial-network",
                                      "trial-request",    "kept-confirming", "kept-local",
                                      "kept-network",     "kept-request"};
  if (!health.pending)
    return health.recorded ? "confirmed" : names[BOOT_HEALTH_NOTHING];
  return names[missing + (boot_health_kept() ? 4 : 0)];
}

void boot_health_fail(void) {
  health.missing = BOOT_HEALTH_LOCAL; /* the unit could not bring up its own parts */
  boot_health_core_fail(&health);
}

boot_health_other_t boot_health_other(char *version) {
#if RVC_SIGNED_ROLLBACK
  // Classify the other slot for recovery. Only a verified target can be selected.
  memset(version, 0, 33);
  if (health.pending)
    return BOOT_HEALTH_OTHER_TRIAL;
  const esp_partition_t *slot = previous_slot();
  uint8_t header[24];
  if (!slot || esp_partition_read(slot, 0, header, sizeof(header)) != ESP_OK)
    return BOOT_HEALTH_OTHER_UNKNOWN;
  bool erased = true;
  for (size_t i = 0; i < sizeof(header); ++i)
    erased = erased && header[i] == 0xff;
  if (erased)
    return BOOT_HEALTH_OTHER_NONE;
  if (!verified_slot(slot, false)) {
    if (!known_stock(slot))
      return BOOT_HEALTH_OTHER_UNKNOWN;
    memcpy(version, "2.0.8", sizeof("2.0.8"));
    return BOOT_HEALTH_OTHER_STOCK;
  }
  if (esp_partition_read(slot, BOOT_IMAGE_VERSION_OFFSET, version, 32) != ESP_OK)
    return BOOT_HEALTH_OTHER_UNKNOWN;
  for (unsigned i = 0; i < 32 && version[i]; ++i)
    if (version[i] < 32 || version[i] > 126)
      version[i] = '?';
  return BOOT_HEALTH_OTHER_PREVIOUS;
#else
  char project[32];
  uint8_t id[BOOT_HEALTH_ID_BYTES], recorded[BOOT_HEALTH_ID_BYTES];
  const esp_partition_t *slot = previous_slot();
  memset(version, 0, 33);
  if (health.pending)
    return boot_health_core_other(&health, false, false, false);
  bool read =
      slot && esp_partition_read(slot, BOOT_IMAGE_VERSION_OFFSET, version, 32) == ESP_OK &&
      esp_partition_read(slot, BOOT_IMAGE_PROJECT_OFFSET, project, sizeof(project)) == ESP_OK &&
      esp_partition_read(slot, BOOT_IMAGE_ID_OFFSET, id, sizeof(id)) == ESP_OK;
  for (unsigned i = 0; i < 32 && version[i]; ++i)
    if (version[i] < 32 || version[i] > 126)
      version[i] = '?';
  bool ours = read && image_family(project, esp_app_get_description()->project_name);
  bool stock = read && !ours && stock_recorded(recorded) && !memcmp(id, recorded, sizeof(id));
  return boot_health_core_other(&health, read && previous_bootable(NULL), ours, stock);
#endif
}

bool boot_health_select_other(bool stock) { return boot_health_core_leave(&health, stock); }
