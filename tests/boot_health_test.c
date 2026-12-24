/* The boot health check (docs/BOOT_HEALTH.md), on the host.
 *
 * Part 1 tests the pieces of main/boot_health_core.c: the record, the image check, the otadata
 * plan. Part 2 runs the firmware's own app_main() with main/boot_health.c on a model unit:
 * two application slots, otadata, one NVS record, RTC memory and a bootloader that knows one
 * rule, "start the slot of the highest valid sequence number". Every scenario is then repeated
 * with a loss of power and with a reset injected at every flash write, every record write and
 * every second of the start. The unit's factory record is part of the model: a first
 * installation has to draw it before Matter can start (docs/FACTORY_DATA.md). So is what makes
 * the unit reachable: the network, a fabric, the LAN service and the owner's request. */
#include "main/boot_health.h"
#include "main/boot_health_core.h"
#include "main/mcu_link.h"
#include "main/update_progress.h"
#include "tests/support/boot_health_platform.h"
#include <assert.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* ---------------------------------------------------------------- model unit */

enum { STOCK, IMAGE_A, IMAGE_P, NOTHING };
#define SLOT_BYTES 0x800u
#define SECTOR 0x100u /* the model's otadata sector */
static uint8_t slots[2][SLOT_BYTES], otadata[2 * SECTOR];
static const esp_partition_t parts[3] = {
    {ESP_PARTITION_TYPE_APP, 0x10, 0x10000, SLOT_BYTES, SECTOR},
    {ESP_PARTITION_TYPE_APP, 0x11, 0x20000, SLOT_BYTES, SECTOR},
    {ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, 0xD000, 2 * SECTOR, SECTOR}};
static struct {
  bool present, unusable, store_fails, staged_valid;
  uint8_t bytes[BOOT_HEALTH_RECORD_BYTES], staged[BOOT_HEALTH_RECORD_BYTES];
  unsigned stores;
} record;
static struct {
  bool present;
  uint8_t id[BOOT_HEALTH_ID_BYTES];
} stock_record;     /* the key "stock" beside the record */
static int running; /* slot the model bootloader started */
static unsigned acknowledged, otadata_erases, otadata_writes, read_errors_from;
static bool otadata_write_fails, mark_fails; /* the flash or the bootloader state refuses */

/* Fault injection: a countdown over every point at which the unit can lose power or reset. */
enum { RAN = 0, RESET, POWER_LOST, CONFIRMED, STAYED, RETURNED };
static jmp_buf unit;
static int fault_at, fault_kind;
static void point(void) {
  if (fault_at > 0 && --fault_at == 0)
    longjmp(unit, fault_kind);
}

static uint32_t crc_raw(uint32_t crc, const uint8_t *data, size_t size) {
  for (size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit)
      crc = crc & 1 ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
  }
  return crc;
}
static uint32_t le32(const uint8_t *bytes) {
  return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 |
         (uint32_t)bytes[3] << 24;
}
static void put_le32(uint8_t *bytes, uint32_t value) {
  for (int i = 0; i < 4; ++i)
    bytes[i] = (uint8_t)(value >> (8 * i));
}
/* An otadata entry as ESP-IDF writes it: the CRC of the sequence number, started at zero. */
static void entry(uint8_t *at, uint32_t sequence, uint32_t state) {
  memset(at, 0xFF, 32);
  put_le32(at, sequence);
  put_le32(at + 24, state);
  put_le32(at + 28, ~crc_raw(0, at, 4));
}
static bool entry_ok(const uint8_t *at) {
  return le32(at) != 0xFFFFFFFFu && le32(at + 28) == ~crc_raw(0, at, 4);
}
/* The one rule assumed of the manufacturer's bootloader. `strict` adds what a current ESP-IDF
 * bootloader does besides: it skips entries marked invalid (3) or aborted (4). */
static int bootloader(const uint8_t *data, bool strict) {
  int best = -1;
  for (int i = 0; i < 2; ++i) {
    const uint8_t *at = data + i * SECTOR;
    uint32_t state = le32(at + 24);
    if (!entry_ok(at) || (strict && (state == 3 || state == 4)))
      continue;
    if (best < 0 || le32(at) > le32(data + best * SECTOR))
      best = i;
  }
  return best < 0 ? 0 : (int)((le32(data + best * SECTOR) - 1) % 2);
}

static void sha256(const uint8_t *data, size_t size, uint8_t *digest) {
  psa_hash_operation_t sha = psa_hash_operation_init();
  size_t length = 0;
  assert(psa_hash_setup(&sha, PSA_ALG_SHA_256) == PSA_SUCCESS &&
         psa_hash_update(&sha, data, size) == PSA_SUCCESS &&
         psa_hash_finish(&sha, digest, 32, &length) == PSA_SUCCESS && length == 32);
  psa_hash_abort(&sha);
}
/* An application image: header, two segments, padding with the XOR checksum, and the SHA-256
 * digest when `digest` is set. The identifier sits where ESP-IDF puts the ELF hash. Returns the
 * length. */
static size_t build_image(uint8_t *out, uint8_t id, bool digest) {
  /* The descriptor's version and project name: this project's for A and P, another for the
   * manufacturer's image. */
  char version[32] = {0}, project[32] = {0};
  strcpy(version, id == 0x11 ? "0.8.0" : id == 0x22 ? "0.9.0" : "synthetic-stock\x01");
  strcpy(project, id == 0x11 || id == 0x22 ? "airpurifier_3h_matter" : "synthetic_stock");
  size_t length = 0;
  uint8_t checksum = 0xEF;
  memset(out, 0xFF, SLOT_BYTES);
  memset(out, 0, 24);
  out[0] = 0xE9;
  out[1] = 2;
  out[23] = digest;
  length = 24;
  static const uint32_t sizes[2] = {0x200, 0x64};
  for (int segment = 0; segment < 2; ++segment) {
    put_le32(out + length, 0x3F400020u + (uint32_t)segment * 0x10000u);
    put_le32(out + length + 4, sizes[segment]);
    length += 8;
    for (uint32_t i = 0; i < sizes[segment]; ++i) {
      out[length + i] =
          (uint8_t)((i * 73u + id) ^ ((i >> 2) * 29u + (uint32_t)segment * 5u + i * i));
      if (segment == 0 && length + i >= BOOT_IMAGE_ID_OFFSET &&
          length + i < BOOT_IMAGE_ID_OFFSET + 32)
        out[length + i] = id;
      if (segment == 0 && length + i >= BOOT_IMAGE_VERSION_OFFSET &&
          length + i < BOOT_IMAGE_VERSION_OFFSET + 32)
        out[length + i] = (uint8_t)version[length + i - BOOT_IMAGE_VERSION_OFFSET];
      if (segment == 0 && length + i >= BOOT_IMAGE_PROJECT_OFFSET &&
          length + i < BOOT_IMAGE_PROJECT_OFFSET + 32)
        out[length + i] = (uint8_t)project[length + i - BOOT_IMAGE_PROJECT_OFFSET];
      checksum ^= out[length + i];
    }
    length += sizes[segment];
  }
  size_t padding = 16 - length % 16;
  memset(out + length, 0, padding);
  out[length + padding - 1] = checksum;
  length += padding;
  if (digest) {
    sha256(out, length, out + length);
    length += 32;
  }
  return length;
}
static int image_in(int slot) {
  uint8_t id = slots[slot][BOOT_IMAGE_ID_OFFSET];
  return slots[slot][0] != 0xE9 ? NOTHING : id == 0x11 ? IMAGE_A : id == 0x22 ? IMAGE_P : STOCK;
}
static const uint8_t ids[3] = {0x5C, 0x11, 0x22}; /* STOCK, IMAGE_A, IMAGE_P */

/* ---- the platform of main/boot_health.c ---- */

const esp_partition_t *esp_partition_find_first(int type, int subtype, const char *label) {
  assert(type == ESP_PARTITION_TYPE_DATA && subtype == ESP_PARTITION_SUBTYPE_DATA_OTA && !label);
  return &parts[2];
}
static uint8_t *memory_of(const esp_partition_t *partition, size_t offset, size_t size) {
  assert(partition >= parts && partition < parts + 3 && offset + size <= partition->size);
  return (partition == &parts[2] ? otadata : slots[partition - parts]) + offset;
}
static unsigned reads;
esp_err_t esp_partition_read(const esp_partition_t *partition, size_t offset, void *data,
                             size_t size) {
  if (read_errors_from && ++reads >= read_errors_from)
    return ESP_FAIL;
  memcpy(data, memory_of(partition, offset, size), size);
  return ESP_OK;
}
esp_err_t esp_partition_erase_range(const esp_partition_t *partition, size_t offset, size_t size) {
  /* Only otadata, one whole sector: an application slot is never erased by the health check. */
  assert(partition == &parts[2] && size == SECTOR && offset % SECTOR == 0);
  point();
  memset(memory_of(partition, offset, size), 0xFF, size / 2); /* power may fail half-way */
  point();
  memset(memory_of(partition, offset, size), 0xFF, size);
  ++otadata_erases;
  return ESP_OK;
}
esp_err_t esp_partition_write(const esp_partition_t *partition, size_t offset, const void *data,
                              size_t size) {
  assert(partition == &parts[2] && size == 32 && offset % SECTOR == 0);
  if (otadata_write_fails)
    return ESP_FAIL;
  uint8_t *at = memory_of(partition, offset, size);
  point();
  for (size_t i = 0; i < size; ++i) {
    if (i == 16 || i == 30)
      point(); /* a torn entry: its CRC is not there yet */
    at[i] &= ((const uint8_t *)data)[i];
  }
  ++otadata_writes;
  return ESP_OK;
}
const esp_partition_t *esp_ota_get_running_partition(void) { return &parts[running]; }
const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *start) {
  assert(!start);
  return &parts[!running];
}
unsigned esp_ota_get_app_partition_count(void) { return 2; }
esp_err_t esp_ota_get_state_partition(const esp_partition_t *partition,
                                      esp_ota_img_states_t *state) {
  for (int i = 0; i < 2; ++i)
    if (entry_ok(otadata + i * SECTOR) &&
        (int)((le32(otadata + i * SECTOR) - 1) % 2) == (int)(partition - parts)) {
      *state = (esp_ota_img_states_t)le32(otadata + i * SECTOR + 24);
      return ESP_OK;
    }
  return ESP_FAIL;
}
esp_err_t esp_ota_mark_app_valid_cancel_rollback(void) {
  ++acknowledged;
  point();
  if (mark_fails)
    return ESP_FAIL;
  for (int i = 0; i < 2; ++i)
    if (entry_ok(otadata + i * SECTOR) && (int)((le32(otadata + i * SECTOR) - 1) % 2) == running &&
        le32(otadata + i * SECTOR + 24) == ESP_OTA_IMG_PENDING_VERIFY)
      entry(otadata + i * SECTOR, le32(otadata + i * SECTOR), 2);
  return ESP_OK;
}
/* The descriptor of the running image, as the image carries it. */
const esp_app_desc_t *esp_app_get_description(void) {
  static esp_app_desc_t description;
  memcpy(&description, slots[running] + 24 + 8, sizeof(description));
  return &description;
}
esp_err_t nvs_open(const char *name, int mode, nvs_handle_t *handle) {
  assert(!strcmp(name, "boot_health"));
  if (record.unusable || (mode == NVS_READONLY && !record.present && !record.stores))
    return ESP_ERR_NVS_NOT_FOUND;
  *handle = 7;
  record.staged_valid = false;
  return ESP_OK;
}
esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *data, size_t *size) {
  if (!strcmp(key, "stock")) {
    assert(handle == 7 && *size == BOOT_HEALTH_ID_BYTES);
    if (!stock_record.present)
      return ESP_ERR_NVS_NOT_FOUND;
    memcpy(data, stock_record.id, sizeof(stock_record.id));
    return ESP_OK;
  }
  assert(handle == 7 && !strcmp(key, "state") && *size == BOOT_HEALTH_RECORD_BYTES);
  if (!record.present)
    return ESP_ERR_NVS_NOT_FOUND;
  memcpy(data, record.bytes, sizeof(record.bytes));
  return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *data, size_t size) {
  if (!strcmp(key, "stock")) {
    assert(handle == 7 && size == BOOT_HEALTH_ID_BYTES && !stock_record.present);
    if (record.store_fails)
      return ESP_FAIL;
    memcpy(stock_record.id, data, size);
    stock_record.present = true;
    return ESP_OK;
  }
  assert(handle == 7 && !strcmp(key, "state") && size == BOOT_HEALTH_RECORD_BYTES);
  if (record.store_fails)
    return ESP_FAIL;
  /* NVS writes the new value before it drops the old one: a power cut leaves one of them. */
  point();
  memcpy(record.staged, data, size);
  memcpy(record.bytes, record.staged, sizeof(record.bytes));
  record.present = true;
  ++record.stores;
  return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t handle) {
  assert(handle == 7);
  return ESP_OK;
}
void nvs_close(nvs_handle_t handle) { assert(handle == 7); }
void esp_restart(void) { longjmp(unit, RESET); }
static char warnings[1024];
void boot_health_test_warning(const char *format, ...) {
  size_t used = strlen(warnings);
  va_list args;
  va_start(args, format);
  vsnprintf(warnings + used, sizeof(warnings) - used, format, args);
  va_end(args);
  used = strlen(warnings);
  if (used + 1 < sizeof(warnings))
    strcat(warnings, "\n");
}

/* ---- the rest of the firmware, as app_main() sees it ---- */

void app_main(void);
static struct {
  int healthy_at;     /* second from which the unit is healthy; -1: never */
  bool storage_error; /* storage_map_init_system() fails */
  bool crash_early;   /* a crash right after the storage came up */
  bool no_uart;       /* the UART to the MCU cannot be set up */
  /* Reachability. All zero is a unit on its network that its owner asks at once. */
  bool no_network;   /* no Wi-Fi network is configured */
  int addressed_at;  /* second of a start from which the station has its address; -1: never */
  int network_after; /* seconds since the installation during which the network is away */
  bool fabric;       /* a Matter fabric is commissioned */
  bool no_lan;       /* the MIIO LAN service does not run (no identity, no token) */
  int answered_at;   /* second of a start at which the owner's request is answered; -1: never */
  bool mac_crc;      /* the base MAC's eFuse CRC fails; the Wi-Fi start then aborts */
} behaviour[3];
#define RUN_SECONDS 310 /* a start is watched this long: past the last deadline */
static int ticks, releases, last_confirm_tick, seconds_total;
static bool maintenance_blocked, watch_confirmed;
static const char *last_report = "";
/* The unit's factory record (docs/FACTORY_DATA.md), as far as a start depends on it. It lives in
 * the device records, which no reset, loss of power or change of slot touches. A unit fresh from
 * the manufacturer's firmware has none: the first start of our image draws it, before the radio
 * exists and before the Matter stack is created, and Matter starts only with a record. The steps
 * and their order are those of main/factory_record.c, whose own test covers the content. */
static struct {
  bool present;    /* the seal is on flash */
  bool copies;     /* the provider's keys were derived from it */
  bool no_entropy; /* the entropy bracket cannot be opened */
  int seconds;     /* what drawing and computing the verifier take */
  unsigned created;
  bool radio_up, matter_up, source_on;
  int uptime; /* seconds since the start, including the time before the main loop */
} factory;
#define HERE behaviour[image_in(running)]
static bool healthy(void) { return HERE.healthy_at >= 0 && ticks >= HERE.healthy_at; }

void test_error_check(int result) {
  if (result != ESP_OK)
    longjmp(unit, RESET); /* abort(): a panic reset, which keeps RTC memory */
}
int storage_map_init_system(void) { return HERE.storage_error ? ESP_FAIL : ESP_OK; }
esp_err_t esp_netif_init(void) {
  if (HERE.crash_early)
    longjmp(unit, RESET);
  return ESP_OK;
}
esp_err_t esp_event_loop_create_default(void) { return ESP_OK; }
void time_sync_init(void) {}
bool xiaomi_identity_prepare(void) {
  /* Every start comes through here first, with the radio off; the record is what flash holds. */
  factory.radio_up = factory.matter_up = factory.source_on = false;
  factory.uptime = 0;
  return true;
}
void service_manager_tick(void) {
  assert(factory.matter_up); /* MIIO LAN, and with it the onboarding payload, needs the stack */
}
bool wifi_broker_boot_ready(void) { return factory.matter_up && healthy(); }
bool wifi_broker_network_configured(void) { return factory.matter_up && !HERE.no_network; }
bool wifi_broker_station_addressed(void) {
  return wifi_broker_network_configured() && HERE.addressed_at >= 0 && ticks >= HERE.addressed_at &&
         seconds_total >= HERE.network_after;
}
bool matter_lifecycle_commissioned(void) { return HERE.fabric; }
static bool window_open; /* a commissioning window is advertised, in every start */
bool matter_lifecycle_window_open(void) { return window_open; }
bool xiaomi_lan_serving(void) { return factory.matter_up && !HERE.no_lan; }
bool xiaomi_lan_answered(void) {
  return xiaomi_lan_serving() && wifi_broker_station_addressed() && HERE.answered_at >= 0 &&
         ticks >= HERE.answered_at;
}
/* The steps the MCU is shown (docs/UPDATE_PROGRESS.md), as the MIIO side sends them: a value
 * only when it changes. -1 marks a start, -2 the network's state shown again. */
#define STEP_START (-1)
#define STEP_END (-2)
static int steps[2048], step_count;
static void record_step(int step) {
  if (step >= 0 && step_count && steps[step_count - 1] == step)
    return;
  assert(step_count < (int)(sizeof(steps) / sizeof(steps[0])));
  steps[step_count++] = step;
}
bool mcu_link_progress(int request) {
  if (request == MCU_PROGRESS_END)
    record_step(STEP_END);
  else if (request != MCU_PROGRESS_POLL) {
    assert(request >= 0 && request <= 100);
    record_step(request);
  }
  return false;
}
bool test_mac_crc_ignored;
esp_err_t base_mac_check(void) { return HERE.mac_crc ? ESP_ERR_INVALID_CRC : ESP_OK; }
bool station_has_started(void) { return factory.radio_up; }
bool mcu_link_init(void) { return !HERE.no_uart; }
bool mcu_link_start(void) { return true; }
void mcu_link_start_heartbeat(void) {}
void mcu_link_maintenance_blocked(bool blocked) {
  maintenance_blocked = blocked;
  releases += !blocked;
}
bool matter_runtime_start(void) {
  if (HERE.mac_crc && !test_mac_crc_ignored)
    longjmp(unit, RESET); /* the Wi-Fi start reads the MAC again and aborts */
  /* The record step comes first: nothing of the radio or the stack exists yet. */
  assert(!factory.radio_up && !factory.matter_up && !factory.source_on);
  if (!factory.present) {
    if (factory.no_entropy)
      return false; /* no record can be drawn: Matter stays off, UART service goes on */
    factory.source_on = true;
    factory.uptime += factory.seconds; /* the draws and the verifier, before the main loop */
    point();                           /* a fault before the seal is written: no record */
    factory.present = true;
    ++factory.created;
  }
  if (!factory.copies) {
    point(); /* a fault after the seal: the record exists, its copies are finished next time */
    factory.copies = true;
  }
  factory.source_on = false;
  /* Only now the stack, which brings the radio up. */
  factory.radio_up = factory.matter_up = true;
  return true;
}
void matter_runtime_poll(void) { assert(factory.matter_up); }
void matter_lifecycle_service(bool started) { assert(started == factory.matter_up); }
bool mcu_link_poll(void) { return true; }
bool mcu_link_readback_healthy(void) { return healthy(); }
bool mcu_link_desynchronized(void) { return false; }
void vTaskDelay(unsigned period) {
  if (period != 1000)
    return; /* the yield while a slot is hashed */
  point();
  last_report = boot_health_report();
  if (!boot_health_pending() && last_confirm_tick < 0)
    last_confirm_tick = ticks;
  /* Three seconds after the confirmation, or well past the deadlines: the start is over. */
  if (last_confirm_tick >= 0 && ticks >= last_confirm_tick + 3 && !watch_confirmed)
    longjmp(unit, CONFIRMED);
  ++factory.uptime;
  ++seconds_total;
  if (++ticks > RUN_SECONDS)
    longjmp(unit, boot_health_pending() ? STAYED : CONFIRMED);
}

/* ---- running the unit ---- */

static uint8_t pristine_stock[SLOT_BYTES];
static void lose_power(unsigned pattern) {
  size_t size;
  void *retained = boot_health_test_retained(&size);
  memset(retained, pattern % 2 ? 0xFF : 0x00, size);
  if (pattern % 3 == 2) /* or whatever the cells come up with */
    for (size_t i = 0; i < size; ++i)
      ((uint8_t *)retained)[i] = (uint8_t)(i * 37 + pattern);
}
static void install(int slot, int image, bool digest) {
  if (image == NOTHING)
    memset(slots[slot], 0xFF, SLOT_BYTES);
  else
    build_image(slots[slot], ids[image], digest);
}
/* A unit as the manufacturer's updater leaves it: its own application in slot 0, ours in slot 1,
 * selected by an entry whose state bytes were never written. */
static void fresh(void) {
  memset(&record, 0, sizeof(record));
  memset(&stock_record, 0, sizeof(stock_record));
  memset(behaviour, 0, sizeof(behaviour));
  install(0, STOCK, false);
  install(1, IMAGE_A, true);
  memcpy(pristine_stock, slots[0], SLOT_BYTES);
  memset(otadata, 0xFF, sizeof(otadata));
  entry(otadata, 1, 0xFFFFFFFFu);
  entry(otadata + SECTOR, 2, 0xFFFFFFFFu);
  acknowledged = otadata_erases = otadata_writes = read_errors_from = reads = 0;
  otadata_write_fails = mark_fails = false;
  fault_at = 0;
  seconds_total = 0;
  watch_confirmed = false;
  memset(&factory, 0, sizeof(factory));
  step_count = 0;
  lose_power(0);
}
typedef struct {
  int outcome, image, boots, boots_of_a;
} result_t;
/* Starts the unit until it settles: an image is confirmed, an image stays unconfirmed, or the
 * bootloader starts the manufacturer's application. At every start the selected slot must hold
 * a bootable image, and the manufacturer's slot must be as it was. */
static result_t run(void) {
  result_t result = {RAN, NOTHING, 0, 0};
  for (;;) {
    running = bootloader(otadata, false);
    result.image = image_in(running);
    assert(result.image != NOTHING);
    /* A current ESP-IDF bootloader would make the same choice. */
    assert(bootloader(otadata, true) == running);
    if (image_in(0) == STOCK)
      assert(!memcmp(slots[0], pristine_stock, SLOT_BYTES));
    if (result.image == STOCK) {
      result.outcome = RETURNED;
      return result;
    }
    assert(++result.boots <= 24);
    result.boots_of_a += result.image == IMAGE_A;
    ticks = releases = 0;
    last_confirm_tick = -1;
    maintenance_blocked = false;

    record_step(STEP_START);
    int event = setjmp(unit);
    if (event == RAN) {
      app_main();
      event = STAYED; /* app_main() returned: the UART could not be set up, and the image stays */
    }
    if (event == POWER_LOST)
      lose_power((unsigned)result.boots);
    if (event == CONFIRMED || event == STAYED) {
      result.outcome = event;
      return result;
    }
  }
}
/* The same scenario with one fault at every point in turn, of both kinds. `check` judges each
 * outcome. Returns how many points there were. */
static int with_every_fault(void (*prepare)(void), void (*check)(result_t, int kind)) {
  int points = 0;
  for (int kind = RESET; kind <= POWER_LOST; ++kind)
    for (int at = 1;; ++at) {
      prepare();
      fault_at = at;
      fault_kind = kind;
      result_t result = run();
      bool reached = fault_at == 0;
      fault_at = 0;
      if (!reached)
        break; /* the scenario has fewer points than that */
      check(result, kind);
      ++points;
    }
  return points;
}
static boot_health_record_t stored(void) {
  boot_health_record_t decoded = {0};
  assert(record.present && boot_health_record_decode(record.bytes, &decoded));
  return decoded;
}
static bool confirmed_is(int image) {
  boot_health_record_t decoded = stored();
  uint8_t id[BOOT_HEALTH_ID_BYTES];
  memset(id, ids[image], sizeof(id));
  return !memcmp(decoded.confirmed, id, sizeof(id));
}

/* ---------------------------------------------------------------- scenarios */

/* First installation by the manufacturer's updater; the image becomes healthy after 5 s. The
 * unit has no factory record: this start draws it. */
static void first_healthy(void) {
  fresh();
  behaviour[IMAGE_A].healthy_at = 5;
}
static void check_first_healthy(result_t result, int kind) {
  (void)kind;
  /* One fault costs at most one start; a healthy image is never given up for it. */
  assert(result.outcome == CONFIRMED && result.image == IMAGE_A && result.boots <= 2);
  assert(confirmed_is(IMAGE_A) && !otadata_erases && !otadata_writes && !acknowledged);
  assert(bootloader(otadata, false) == 1 && !maintenance_blocked);
  /* The record was drawn once, whatever the fault, and is complete. */
  assert(factory.present && factory.copies && factory.created == 1);
}
/* First installation on a unit whose record cannot be drawn (no entropy bracket): Matter never
 * starts, so the image is never healthy. */
static void first_without_record(void) {
  fresh();
  behaviour[IMAGE_A].healthy_at = 0;
  factory.no_entropy = true;
}
static void check_first_without_record(result_t result, int kind) {
  (void)kind;
  assert(result.outcome == RETURNED && result.boots_of_a <= 7);
  assert(!factory.present && factory.created == 0 && bootloader(otadata, false) == 0);
}
/* First installation; the image never becomes healthy although its record is drawn. */
static void first_unhealthy(void) {
  fresh();
  behaviour[IMAGE_A].healthy_at = -1;
}
static void check_first_unhealthy(result_t result, int kind) {
  (void)kind;
  /* Three starts to the deadline, one more for the fault, and three again when power failed
   * between resetting the count and selecting the slot. */
  assert(result.outcome == RETURNED && result.boots_of_a <= 7);
  assert(bootloader(otadata, false) == 0 && bootloader(otadata, true) == 0);
}
/* An update from one of our images, confirmed earlier, to an image that never becomes healthy. */
static void update_unhealthy(void) {
  fresh();
  install(0, IMAGE_P, true);
  behaviour[IMAGE_P].healthy_at = 2;
  behaviour[IMAGE_A].healthy_at = -1;
  boot_health_record_t before = {{0}, {0}, 0};
  memset(before.confirmed, ids[IMAGE_P], sizeof(before.confirmed));
  boot_health_record_encode(&before, record.bytes);
  record.present = true;
  entry(otadata, 3, 2);          /* the old image, marked valid by ESP-IDF */
  entry(otadata + SECTOR, 4, 0); /* the update, state "new" as esp_ota_set_boot_partition writes */
}
static void check_update_unhealthy(result_t result, int kind) {
  (void)kind;
  /* Back on the old image, which is still the confirmed one and is not on trial again. */
  assert(result.outcome == CONFIRMED && result.image == IMAGE_P && result.boots_of_a <= 7);
  assert(confirmed_is(IMAGE_P) && bootloader(otadata, false) == 0);
}
/* A crash right after start, every time. */
static void crash_loop(void) {
  fresh();
  behaviour[IMAGE_A].crash_early = true;
}
/* Storage that cannot be initialised: the start aborts before any record can be read. */
static void no_storage(void) {
  fresh();
  behaviour[IMAGE_A].storage_error = true;
  record.unusable = true;
}
static void check_returned(result_t result, int kind) {
  (void)kind;
  assert(result.outcome == RETURNED && result.boots_of_a <= 8);
}
static void check_no_storage(result_t result, int kind) {
  (void)kind;
  /* With no usable record the count lives in RTC memory alone. One fault costs at most one more
   * round of starts: a loss of power empties the count, and a reset between clearing the count
   * and finishing the selection starts it again. */
  assert(result.outcome == RETURNED && result.boots_of_a <= 2 * (BOOT_HEALTH_MAX_BOOTS + 1));
}

/* First installation of an image that works on a unit nobody can reach: as a unit is today, with
 * no network configuration and no LAN identity (the stock records are not imported). */
static void first_unconfigured(void) {
  fresh();
  behaviour[IMAGE_A].healthy_at = 2;
  behaviour[IMAGE_A].no_network = behaviour[IMAGE_A].no_lan = true;
}
/* The same with a configured network that never gives an address: a wrong password, an access
 * point that is gone, an image whose Wi-Fi does not work. */
static void first_unaddressed(void) {
  fresh();
  behaviour[IMAGE_A].healthy_at = 2;
  behaviour[IMAGE_A].addressed_at = -1;
}
/* On the network with the LAN service, and the holder of the token never asks: a token that was
 * imported wrongly looks like this. */
static void first_unasked(void) {
  fresh();
  behaviour[IMAGE_A].healthy_at = 2;
  behaviour[IMAGE_A].answered_at = -1;
}
static void check_first_unreachable(result_t result, int kind) {
  (void)kind;
  assert(result.outcome == RETURNED && result.boots_of_a <= 7);
  assert(bootloader(otadata, false) == 0 && bootloader(otadata, true) == 0);
  assert(!record.present || !confirmed_is(IMAGE_A));
}
/* An update from one of our images, confirmed earlier, to an image that works and never gets an
 * address. */
static void update_unaddressed(void) {
  update_unhealthy();
  behaviour[IMAGE_A].healthy_at = 2;
  behaviour[IMAGE_A].addressed_at = -1;
  behaviour[IMAGE_A].answered_at = -1;
}

static void reachability(void) {
  result_t result;
  int points;

  /* --- first installation: the unit works and cannot be reached --- */
  first_unconfigured();
  result = run();
  /* Nothing can give it an address in a start, so each start ends at the local deadline. */
  assert(result.outcome == RETURNED && result.boots_of_a == BOOT_HEALTH_MAX_BOOTS);
  assert(seconds_total == 3 * BOOT_HEALTH_LOCAL_SECONDS && !strcmp(last_report, "trial-network"));
  assert(otadata_writes == 1 && !confirmed_is(IMAGE_A));
  points = with_every_fault(first_unconfigured, check_first_unreachable);
  first_unaddressed();
  warnings[0] = '\0';
  result = run();
  assert(result.outcome == RETURNED && result.boots_of_a == BOOT_HEALTH_MAX_BOOTS);
  /* Every restart of the check says which check is missing and which start it was. */
  assert(!strcmp(warnings,
                 "Not healthy: network check missing at start 1 of 3; restarting\n"
                 "Not healthy: network check missing at start 2 of 3; restarting\n"
                 "Not healthy after 3 starts (network check missing): starting the other slot\n"));
  assert(seconds_total == 3 * BOOT_HEALTH_REACH_SECONDS && !strcmp(last_report, "trial-network"));
  points += with_every_fault(first_unaddressed, check_first_unreachable);
  first_unasked();
  warnings[0] = '\0';
  result = run();
  assert(result.outcome == RETURNED && result.boots_of_a == BOOT_HEALTH_MAX_BOOTS);
  assert(strstr(warnings, "request check missing at start 2 of 3"));
  assert(seconds_total == 3 * BOOT_HEALTH_REACH_SECONDS && !strcmp(last_report, "trial-request"));
  points += with_every_fault(first_unasked, check_first_unreachable);
  /* The same unit with its commissioning window advertised:
   * on the network without a fabric, a commissioner can reach it, so it is confirmed in its
   * first start and the token holder is not waited for. */
  first_unasked();
  window_open = true;
  result = run();
  window_open = false;
  assert(result.outcome == CONFIRMED && result.boots_of_a == 1 && confirmed_is(IMAGE_A));
  /* An update of this firmware on a unit with no network (a factory reset during its trial):
   * its owner sets it up when they choose, so working is enough. */
  update_unaddressed();
  behaviour[IMAGE_A].no_network = behaviour[IMAGE_A].no_lan = true;
  result = run();
  assert(result.outcome == CONFIRMED && result.boots == 1 && last_confirm_tick == 2);
  assert(confirmed_is(IMAGE_A) && !strcmp(last_report, "confirmed"));
  /* An address and nothing on it to talk to; a fabric and no address. */
  first_unasked();
  behaviour[IMAGE_A].no_lan = true;
  result = run();
  assert(result.outcome == RETURNED && !strcmp(last_report, "trial-network"));
  first_unaddressed();
  behaviour[IMAGE_A].fabric = true;
  result = run();
  assert(result.outcome == RETURNED && seconds_total == 3 * BOOT_HEALTH_REACH_SECONDS);
  assert(points > 3000);
  printf("first installation, working and unreachable: back to the previous slot; %d fault "
         "points\n",
         points);

  /* --- first installation: reachable late --- */
  /* The owner's request in the last second of the window, and the address one second late. */
  first_unasked();
  behaviour[IMAGE_A].answered_at = BOOT_HEALTH_REACH_SECONDS;
  result = run();
  assert(result.outcome == CONFIRMED && result.boots == 1 &&
         last_confirm_tick == BOOT_HEALTH_REACH_SECONDS && confirmed_is(IMAGE_A));
  first_unaddressed();
  behaviour[IMAGE_A].addressed_at = BOOT_HEALTH_REACH_SECONDS + 1;
  result = run();
  assert(result.outcome == RETURNED && result.boots_of_a == BOOT_HEALTH_MAX_BOOTS);
  /* Reachable, and working only after the local deadline: the longer window is not for that. */
  first_healthy();
  behaviour[IMAGE_A].healthy_at = BOOT_HEALTH_LOCAL_SECONDS + 1;
  result = run();
  assert(result.outcome == RETURNED && seconds_total == 3 * BOOT_HEALTH_LOCAL_SECONDS);
  /* A fabric and an address are enough without the LAN service. */
  first_unasked();
  behaviour[IMAGE_A].no_lan = behaviour[IMAGE_A].fabric = true;
  behaviour[IMAGE_A].addressed_at = 40;
  result = run();
  assert(result.outcome == CONFIRMED && result.boots == 1 && last_confirm_tick == 40);
  /* The network comes back during the third start: the wait spans the starts. */
  first_healthy();
  behaviour[IMAGE_A].network_after = 2 * BOOT_HEALTH_REACH_SECONDS + 30;
  result = run();
  assert(result.outcome == CONFIRMED && result.boots == 3 && last_confirm_tick == 30);
  puts("first installation, reachable late: confirmed inside the window, given back after it");

  /* --- update from one of our images --- */
  update_unaddressed();
  result = run();
  assert(result.outcome == CONFIRMED && result.image == IMAGE_P && result.boots_of_a == 3);
  assert(confirmed_is(IMAGE_P) && otadata_writes == 1);
  points = with_every_fault(update_unaddressed, check_update_unhealthy);
  assert(points > 1000);
  /* On the network with the LAN service: confirmed without waiting for a request, because the
   * image it replaces was confirmed with the same token. */
  update_unaddressed();
  behaviour[IMAGE_A].addressed_at = 9;
  result = run();
  assert(result.outcome == CONFIRMED && result.image == IMAGE_A && last_confirm_tick == 9);
  /* Not so when the record that says so is lost: then the request is waited for. */
  update_unaddressed();
  behaviour[IMAGE_A].addressed_at = 9;
  record.present = false;
  behaviour[IMAGE_P].healthy_at = -1;
  result = run();
  assert(result.image == IMAGE_P && result.boots_of_a == 3 && otadata_writes == 1);
  /* A router that is off for twelve minutes costs two starts, not the update. */
  update_unaddressed();
  behaviour[IMAGE_A].addressed_at = 20;
  behaviour[IMAGE_A].network_after = 12 * 60;
  result = run();
  assert(result.outcome == CONFIRMED && result.image == IMAGE_A && result.boots == 3 &&
         !otadata_writes);
  printf("update that cannot be reached: back on the confirmed image; %d fault points\n", points);

  /* --- a confirmed image is not judged again --- */
  first_healthy();
  result = run();
  assert(result.outcome == CONFIRMED && record.stores == 2);
  behaviour[IMAGE_A].healthy_at = behaviour[IMAGE_A].addressed_at = -1;
  behaviour[IMAGE_A].no_network = behaviour[IMAGE_A].no_lan = true;
  watch_confirmed = true;
  for (unsigned power = 0; power < 3; ++power) {
    result = run();
    assert(result.outcome == CONFIRMED && result.boots == 1 && ticks > RUN_SECONDS);
    assert(record.stores == 2 && !otadata_erases && !otadata_writes && confirmed_is(IMAGE_A));
    assert(!strcmp(last_report, "confirmed") && !boot_health_kept() && !boot_health_may_return());
    lose_power(power);
  }
  puts("confirmed image without a network: stays, nothing counted or written");

  /* --- nothing to go back to: kept, and commissioning is let in --- */
  first_unconfigured();
  install(0, NOTHING, false);
  for (int start = 1; start <= 5; ++start) {
    running = 1;
    ticks = releases = 0;
    last_confirm_tick = -1;
    int event = setjmp(unit);
    if (event == RAN)
      app_main();
    /* Kept from the first start (no way back is known at once), unconfirmed. */
    assert(event == STAYED && !otadata_erases);
    /* Kept, unconfirmed. Nothing has to stay readable for another image, so the unit may be
     * commissioned, which is what can make it reachable. */
    assert(boot_health_pending() && boot_health_kept() && !boot_health_may_return());
    assert(!maintenance_blocked && releases == 1 && !strcmp(last_report, "kept-network"));
  }
  behaviour[IMAGE_A].no_network = false;
  behaviour[IMAGE_A].fabric = true;
  behaviour[IMAGE_A].addressed_at = 100;
  result = run();
  assert(result.outcome == CONFIRMED && last_confirm_tick == 100 && confirmed_is(IMAGE_A));
  puts("nothing to go back to: kept unconfirmed until it can be reached");
}

/* The rule and its deadlines on their own, with a port that only counts. */
static unsigned core_restarts;
static bool core_previous_confirmed;
static bool core_load(void *context, uint8_t *bytes) {
  boot_health_record_t was = {{0}, {0}, 0};
  (void)context;
  memset(was.confirmed, 0x22, sizeof(was.confirmed));
  boot_health_record_encode(&was, bytes);
  return true;
}
static bool core_store(void *context, const uint8_t *bytes) {
  (void)context, (void)bytes;
  return true;
}
static bool core_no(void *context) {
  (void)context;
  return false;
}
static bool core_previous_is(void *context, const uint8_t *id) {
  (void)context;
  return core_previous_confirmed && id[0] == 0x22;
}
static bool core_yes(void *context) {
  (void)context;
  return true;
}
static void core_restart(void *context) {
  (void)context;
  ++core_restarts;
}
static bool core_bootable;
static bool core_previous_bootable(void *context) {
  (void)context;
  return core_bootable;
}
static void rule(void) {
  static const boot_health_port_t port = {
      NULL,    core_load, core_store,  core_previous_bootable, core_previous_is,
      core_no, core_yes,  core_restart};
  static const uint8_t image[BOOT_HEALTH_ID_BYTES] = {0x11};
  for (int update = 0; update < 2; ++update)
    for (unsigned bits = 0; bits < 128; ++bits) {
      boot_health_rtc_t rtc = {0};
      boot_health_t state;
      const boot_health_evidence_t evidence = {bits & 1,  bits & 2,  bits & 4, bits & 8,
                                               bits & 16, bits & 32, bits & 64};
      core_previous_confirmed = update;
      core_bootable = true; /* a way back; without one, alone_at_start() */
      boot_health_core_begin(&state, &port, &rtc, image);
      boot_health_core_storage_ready(&state);
      assert(state.pending && state.update == update && !state.alone);
      boot_health_wait_t expected = !evidence.local ? BOOT_HEALTH_LOCAL
                                    : !evidence.configured
                                        ? (update ? BOOT_HEALTH_NOTHING : BOOT_HEALTH_NETWORK)
                                    : !evidence.addressed         ? BOOT_HEALTH_NETWORK
                                    : evidence.fabric             ? BOOT_HEALTH_NOTHING
                                    : evidence.window             ? BOOT_HEALTH_NOTHING
                                    : !evidence.lan               ? BOOT_HEALTH_NETWORK
                                    : update || evidence.answered ? BOOT_HEALTH_NOTHING
                                                                  : BOOT_HEALTH_REQUEST;
      assert(boot_health_core_missing(&state, &evidence) == expected);
      /* A window counts only on a network the unit is addressed on.
       * Without an address it changes nothing. */
      if (evidence.window && evidence.local && evidence.configured && evidence.addressed)
        assert(expected == BOOT_HEALTH_NOTHING);
      /* No address without a configured network, whatever the driver says: only an update of
       * this firmware is judged on working alone. */
      if (!evidence.configured && update)
        assert(expected == (evidence.local ? BOOT_HEALTH_NOTHING : BOOT_HEALTH_LOCAL));
      else if (!evidence.configured || !evidence.addressed)
        assert(expected == BOOT_HEALTH_LOCAL || expected == BOOT_HEALTH_NETWORK);
      /* One second before its deadline nothing happens; at the deadline the start ends. */
      unsigned deadline = expected == BOOT_HEALTH_LOCAL || !evidence.configured
                              ? BOOT_HEALTH_LOCAL_SECONDS
                              : BOOT_HEALTH_REACH_SECONDS;
      core_restarts = 0;
      if (expected == BOOT_HEALTH_NOTHING) {
        assert(boot_health_core_tick(&state, &evidence, 0) == expected && !state.pending);
        /* Confirmed: nothing is judged any more, however bad it looks and however late. */
        const boot_health_evidence_t none = {0};
        assert(boot_health_core_tick(&state, &none, 100000) == BOOT_HEALTH_NOTHING);
        boot_health_core_fail(&state);
        assert(!state.pending && !core_restarts);
        continue;
      }
      assert(boot_health_core_tick(&state, &evidence, deadline - 1) == expected);
      assert(state.pending && !core_restarts && !state.staying);
      assert(boot_health_core_tick(&state, &evidence, deadline) == expected);
      assert(state.pending && core_restarts == 1 && !state.staying);
      /* The third start that ends so looks for the way back; it is gone by now (the selection
       * would fail anyway), and the image is kept: no further restart, and it is still confirmed
       * when it earns it. */
      core_bootable = false;
      rtc.boots = BOOT_HEALTH_MAX_BOOTS;
      assert(boot_health_core_tick(&state, &evidence, deadline) == expected);
      assert(state.staying && state.alone && core_restarts == 1);
      assert(boot_health_core_tick(&state, &evidence, deadline + 1000) == expected);
      assert(core_restarts == 1 && state.pending);
      const boot_health_evidence_t all = {true, true, true, true, true, true, true};
      assert(boot_health_core_tick(&state, &all, deadline + 1001) == BOOT_HEALTH_NOTHING);
      assert(!state.pending && !state.staying);
    }
  puts("reachability rule: 256 combinations, each with its deadline");
}

/* No way back from the start (a one-slot table, or an empty other slot): the image is alone at
 * once, never restarted at a deadline, still on trial and confirmed when it earns it. */
static void alone_at_start(void) {
  static const boot_health_port_t port = {
      NULL,    core_load, core_store,  core_previous_bootable, core_previous_is,
      core_no, core_yes,  core_restart};
  static const uint8_t image[BOOT_HEALTH_ID_BYTES] = {0x11};
  const boot_health_evidence_t waiting = {true, true, true, false, true, false, false};
  const boot_health_evidence_t all = {true, true, true, true, true, true, true};
  for (unsigned boots = 0; boots <= BOOT_HEALTH_MAX_BOOTS + 1; ++boots) {
    boot_health_rtc_t rtc = {0};
    boot_health_t state;
    core_bootable = false;
    core_previous_confirmed = false;
    core_restarts = 0;
    boot_health_core_begin(&state, &port, &rtc, image);
    rtc.boots = (uint8_t)boots;
    boot_health_core_storage_ready(&state);
    assert(state.pending && state.alone && state.staying && !core_restarts);
    assert(boot_health_core_tick(&state, &waiting, BOOT_HEALTH_REACH_SECONDS) ==
           BOOT_HEALTH_REQUEST);
    boot_health_core_fail(&state);
    assert(state.pending && !core_restarts);
    assert(boot_health_core_tick(&state, &all, BOOT_HEALTH_REACH_SECONDS + 1) ==
           BOOT_HEALTH_NOTHING);
    assert(!state.pending);
  }
  /* With a way back the same start is not alone, and its deadline restarts it. */
  boot_health_rtc_t rtc = {0};
  boot_health_t state;
  core_bootable = true;
  core_restarts = 0;
  boot_health_core_begin(&state, &port, &rtc, image);
  boot_health_core_storage_ready(&state);
  assert(state.pending && !state.alone && !state.staying);
  assert(boot_health_core_tick(&state, &waiting, BOOT_HEALTH_REACH_SECONDS) == BOOT_HEALTH_REQUEST);
  assert(core_restarts == 1);
  puts("alone at start: kept from the first start, confirmed when it earns it");
}

static void scenarios(void) {
  result_t result;
  int points;

  /* --- first installation, healthy --- */
  first_healthy();
  result = run();
  assert(result.outcome == CONFIRMED && result.boots == 1 && last_confirm_tick == 5);
  assert(!strcmp(last_report, "confirmed"));
  assert(confirmed_is(IMAGE_A) && releases == 1 && !acknowledged && !otadata_writes);
  assert(stored().boots == 0 &&
         record.stores == 2); /* the count of the start, then the confirmation */
  /* The next start is not a trial: nothing is counted or written, whatever the health. */
  behaviour[IMAGE_A].healthy_at = -1;
  record.stores = 100;
  result = run();
  assert(result.outcome == CONFIRMED && last_confirm_tick == 0 && record.stores == 100);
  lose_power(1);
  result = run();
  assert(result.outcome == CONFIRMED && record.stores == 100 && !otadata_writes);
  points = with_every_fault(first_healthy, check_first_healthy);
  assert(points > 20);
  printf("first installation, healthy: confirmed; %d fault points\n", points);
  /* The record of the first start is the record of every later one: after a restart, a loss of
   * power and an update that is given up, nothing is drawn again. */
  first_healthy();
  result = run();
  assert(result.outcome == CONFIRMED && factory.created == 1 && factory.present);
  lose_power(2);
  result = run();
  assert(result.outcome == CONFIRMED && factory.created == 1);
  /* Drawing the record happens before the main loop, whose seconds are what the deadline
   * counts: a slow first start is not a failed one. Far beyond any estimate of the time: */
  first_healthy();
  factory.seconds = 45;
  behaviour[IMAGE_A].healthy_at = 59;
  result = run();
  assert(result.outcome == CONFIRMED && result.boots == 1 && factory.created == 1);
  assert(last_confirm_tick == 59 && factory.uptime > 100);
  /* ... and it does not help an image that is not healthy in time. */
  first_healthy();
  factory.seconds = 45;
  behaviour[IMAGE_A].healthy_at = 61;
  result = run();
  assert(result.outcome == RETURNED && result.boots_of_a == 3 && factory.created == 1);

  /* --- first installation, no record can be drawn --- */
  first_without_record();
  result = run();
  assert(result.outcome == RETURNED && result.boots_of_a == BOOT_HEALTH_MAX_BOOTS);
  assert(!factory.present && !confirmed_is(IMAGE_A));
  /* Installed again on a unit where the record can be drawn: confirmed, with its record. */
  entry(otadata + SECTOR, 4, 0xFFFFFFFFu);
  factory.no_entropy = false;
  result = run();
  assert(result.outcome == CONFIRMED && result.image == IMAGE_A && factory.created == 1);
  points = with_every_fault(first_without_record, check_first_without_record);
  assert(points > 300);
  printf("first installation, no factory record possible: back to the previous slot; %d fault "
         "points\n",
         points);

  /* Healthy only at the last second of the deadline, and one second too late. */
  first_healthy();
  behaviour[IMAGE_A].healthy_at = 59;
  result = run();
  assert(result.outcome == CONFIRMED && result.boots == 1);
  first_healthy();
  behaviour[IMAGE_A].healthy_at = 61;
  result = run();
  assert(result.outcome == RETURNED && result.boots_of_a == 3);

  /* --- first installation, never healthy --- */
  first_unhealthy();
  result = run();
  assert(result.outcome == RETURNED && result.boots_of_a == BOOT_HEALTH_MAX_BOOTS);
  /* One sector of otadata was rewritten: the one that did not hold the running slot's entry. */
  assert(otadata_erases == 1 && otadata_writes == 1 && le32(otadata) == 3 &&
         le32(otadata + 24) == 0xFFFFFFFFu && le32(otadata + SECTOR) == 2 && !acknowledged);
  assert(!confirmed_is(IMAGE_A) && stored().boots == 0);
  /* The image that was given up drew a record at its first start. It stays in the device
   * records, which the manufacturer's application does not know, and is used again when one of
   * our images is installed later: the unit's onboarding payload does not change. */
  assert(factory.present && factory.created == 1);
  /* Installed again without a loss of power in between: it gets its starts again. */
  entry(otadata + SECTOR, 4, 0xFFFFFFFFu);
  otadata_erases = otadata_writes = 0;
  result = run();
  assert(result.outcome == RETURNED && result.boots_of_a == BOOT_HEALTH_MAX_BOOTS &&
         le32(otadata) == 5 && otadata_writes == 1);
  /* ... and, now healthy, it is confirmed. */
  entry(otadata + SECTOR, 6, 0xFFFFFFFFu);
  behaviour[IMAGE_A].healthy_at = 4;
  result = run();
  assert(result.outcome == CONFIRMED && result.image == IMAGE_A && confirmed_is(IMAGE_A));
  assert(factory.created == 1);
  points = with_every_fault(first_unhealthy, check_first_unhealthy);
  assert(points > 300);
  printf("first installation, never healthy: back to the previous slot after %d starts; %d fault "
         "points\n",
         BOOT_HEALTH_MAX_BOOTS, points);

  /* --- crash before the health check can run --- */
  crash_loop();
  result = run();
  assert(result.outcome == RETURNED && result.boots_of_a == BOOT_HEALTH_MAX_BOOTS + 1);
  points = with_every_fault(crash_loop, check_returned);
  /* The same with power lost at every start: the record carries the count. */
  crash_loop();
  for (int boot = 0; boot < 3; ++boot) {
    running = 1;
    lose_power((unsigned)boot);
    if (!setjmp(unit))
      app_main();
    assert(stored().boots == boot + 1 && bootloader(otadata, false) == 1);
  }
  lose_power(9);
  result = run();
  assert(result.outcome == RETURNED && result.boots_of_a == 1);
  no_storage();
  result = run();
  assert(result.outcome == RETURNED && result.boots_of_a == BOOT_HEALTH_MAX_BOOTS + 1 &&
         !record.stores);
  points += with_every_fault(no_storage, check_no_storage);
  /* The case an application cannot cover: storage unusable and power lost before the fourth
   * start, every time. The image is never given up. */
  no_storage();
  for (int boot = 0; boot < 12; ++boot) {
    running = 1;
    lose_power((unsigned)boot);
    for (int start = 0; start < 3; ++start)
      if (!setjmp(unit))
        app_main();
    assert(bootloader(otadata, false) == 1 && !otadata_writes);
  }
  printf("crash loop before the health check: back after %d starts; %d fault points\n",
         BOOT_HEALTH_MAX_BOOTS + 1, points);

  /* --- the UART to the MCU cannot be set up: app_main() gives up at once --- */
  fresh();
  behaviour[IMAGE_A].no_uart = true;
  warnings[0] = '\0';
  result = run();
  assert(result.outcome == RETURNED && result.boots_of_a == BOOT_HEALTH_MAX_BOOTS);
  assert(strstr(warnings, "Not healthy: local check missing at start 1 of 3; restarting\n") &&
         strstr(warnings, "(local check missing): starting the other slot"));

  /* --- the previous slot holds nothing bootable: the image stays --- */
  for (int damage = 0; damage < 4; ++damage) {
    first_unhealthy();
    if (damage == 0)
      install(0, NOTHING, false); /* erased */
    else if (damage == 1)
      slots[0][24 + 8 + 0x80] ^= 1; /* a flipped bit: the checksum fails */
    else if (damage == 2) {
      install(0, IMAGE_P, true);
      slots[0][24 + 8 + 0x200 + 8 + 0x64 + 12 + 5] ^= 0x10; /* a digest that does not match */
    } else
      read_errors_from = 3; /* the flash cannot be read */
    uint8_t before[sizeof(otadata)];
    memcpy(before, otadata, sizeof(otadata));
    for (int start = 1; start <= 6; ++start) {
      running = 1;
      ticks = releases = 0;
      last_confirm_tick = -1;
      reads = 0;
      int event = setjmp(unit);
      if (event == RAN)
        app_main();
      /* No way back is known from the first start: the image stays up from it, unconfirmed,
       * with updates admitted, never restarted at a deadline, and never touches otadata. */
      assert(event == STAYED);
      assert(!memcmp(before, otadata, sizeof(otadata)) && !otadata_erases);
      assert(boot_health_pending() && !maintenance_blocked && releases == 1);
    }
    /* Still able to be confirmed when it does become healthy. */
    behaviour[IMAGE_A].healthy_at = 65;
    running = 1;
    ticks = releases = 0;
    last_confirm_tick = -1;
    reads = 0;
    if (setjmp(unit) == RAN)
      app_main();
    assert(!boot_health_pending() && confirmed_is(IMAGE_A));
  }
  /* No valid otadata at all (the bootloader then starts slot 0 by default) and nothing bootable
   * in the other slot: the same. With a bootable image there, it is selected. */
  for (int other = 0; other < 2; ++other) {
    first_unhealthy();
    memcpy(slots[0], slots[1], SLOT_BYTES);
    install(1, other ? STOCK : NOTHING, false);
    memset(otadata, 0xFF, sizeof(otadata));
    otadata[SECTOR + 3] = 0x12; /* and a damaged entry */
    for (int start = 1; start <= 4; ++start) {
      running = 0;
      ticks = 0;
      last_confirm_tick = -1;
      int event = setjmp(unit);
      if (event == RAN)
        app_main();
      if (other)
        assert(event == RESET);
      else
        assert(event == STAYED && !otadata_writes); /* alone from the first start */
      if (other && start == 3) {
        assert(otadata_writes == 1 && bootloader(otadata, false) == 1 && image_in(1) == STOCK);
        break;
      }
    }
  }
  puts("previous slot not bootable: the image stays and can still be confirmed");

  /* --- the record cannot be kept --- */
  for (int damage = 0; damage < 4; ++damage) {
    for (int healthy_at = -1; healthy_at <= 3; healthy_at += 4) {
      fresh();
      behaviour[IMAGE_A].healthy_at = healthy_at;
      if (damage == 0) {
        record.present = true;
        memset(record.bytes, 0x5A, sizeof(record.bytes)); /* not a record */
      } else if (damage == 1) {
        boot_health_record_t claims = {{0}, {0}, 0};
        memset(claims.confirmed, ids[IMAGE_A], sizeof(claims.confirmed));
        boot_health_record_encode(&claims, record.bytes);
        record.bytes[5] ^= 0x40; /* "confirmed", with a flipped bit: the CRC rejects it */
        record.present = true;
      } else if (damage == 2)
        record.store_fails = true;
      else
        record.unusable = true; /* the namespace cannot be opened */
      result = run();
      if (healthy_at < 0)
        assert(result.outcome == RETURNED && result.boots_of_a == BOOT_HEALTH_MAX_BOOTS);
      else {
        assert(result.outcome == CONFIRMED && result.image == IMAGE_A && result.boots == 1);
        /* Confirmed in RTC memory only, when the record cannot be written: not reported as
         * confirmed, since the next start that reads the record puts the image on trial again. */
        assert(!strcmp(last_report, damage < 2 ? "confirmed" : "trial-confirming"));
      }
    }
  }
  puts("record damaged, unwritable or unreadable: the count in RTC memory decides");

  /* --- update from one of our images --- */
  update_unhealthy();
  result = run();
  assert(result.outcome == CONFIRMED && result.image == IMAGE_P && result.boots_of_a == 3);
  assert(confirmed_is(IMAGE_P) && le32(otadata) == 5 && last_confirm_tick == 0);
  points = with_every_fault(update_unhealthy, check_update_unhealthy);
  /* A healthy update is confirmed and replaces the old image as the confirmed one. */
  update_unhealthy();
  behaviour[IMAGE_A].healthy_at = 7;
  result = run();
  assert(result.outcome == CONFIRMED && result.image == IMAGE_A && confirmed_is(IMAGE_A));
  printf("update that never becomes healthy: back on the confirmed image; %d fault points\n",
         points);

  /* --- two images that both fail do not hand the unit to and fro --- */
  update_unhealthy();
  behaviour[IMAGE_P].healthy_at = -1;
  record.unusable = true; /* so neither can know that it was confirmed */
  uint8_t state_before;
  result = run();
  /* The update gave the unit back once; the old image, failing too, stays. */
  assert(result.outcome == STAYED && result.image == IMAGE_P && otadata_writes == 1);
  /* It is kept although the other image is bootable: what that one cannot read stays unwritten. */
  assert(boot_health_kept() && boot_health_may_return() && !strcmp(last_report, "kept-local"));
  state_before = otadata[0];
  for (int again = 0; again < 3; ++again) {
    result = run();
    assert(result.outcome == STAYED && result.image == IMAGE_P && otadata_writes == 1 &&
           otadata[0] == state_before);
  }
  puts("two failing images: one hand-over, then the unit stays where it is");

  /* --- a bootloader that tracks first boots is told that the image works --- */
  first_healthy();
  entry(otadata + SECTOR, 2, ESP_OTA_IMG_PENDING_VERIFY);
  result = run();
  assert(result.outcome == CONFIRMED && acknowledged == 1 && le32(otadata + SECTOR + 24) == 2);
  first_healthy();
  entry(otadata + SECTOR, 2, ESP_OTA_IMG_NEW);
  result = run();
  assert(result.outcome == CONFIRMED && !acknowledged && le32(otadata + SECTOR + 24) == 0);
}

/* ---------------------------------------------------------------- pieces */

typedef struct {
  const uint8_t *bytes;
  size_t size;
  psa_hash_operation_t sha;
} memory_image_t;
static bool memory_read(void *context, uint32_t offset, void *data, size_t size) {
  memory_image_t *image = (memory_image_t *)context;
  if (offset > image->size || size > image->size - offset)
    return false;
  memcpy(data, image->bytes + offset, size);
  return true;
}
static void memory_start(void *context) {
  assert(psa_hash_setup(&((memory_image_t *)context)->sha, PSA_ALG_SHA_256) == PSA_SUCCESS);
}
static void memory_update(void *context, const void *data, size_t size) {
  assert(psa_hash_update(&((memory_image_t *)context)->sha, data, size) == PSA_SUCCESS);
}
static void memory_finish(void *context, uint8_t *digest) {
  size_t length = 0;
  assert(psa_hash_finish(&((memory_image_t *)context)->sha, digest, 32, &length) == PSA_SUCCESS &&
         length == 32);
}
static bool bootable(const uint8_t *bytes, size_t size, uint32_t slot_bytes) {
  memory_image_t image = {bytes, size, psa_hash_operation_init()};
  const boot_image_reader_t reader = {&image, memory_read, memory_start, memory_update,
                                      memory_finish};
  bool ok = boot_image_bootable(&reader, slot_bytes);
  psa_hash_abort(&image.sha);
  return ok;
}

static void images(void) {
  static uint8_t image[SLOT_BYTES], copy[SLOT_BYTES];
  for (int digest = 0; digest < 2; ++digest) {
    size_t length = build_image(image, 0x33, digest);
    assert(bootable(image, SLOT_BYTES, SLOT_BYTES));
    /* It also fits a slot that is exactly its size, and not one byte less. */
    assert(bootable(image, length, (uint32_t)length) &&
           !bootable(image, length, (uint32_t)length - 1));
    /* Every single-bit change of what is checked makes it unbootable: header fields that are
     * checked, segment headers, data, the checksum and the digest. */
    unsigned rejected = 0, accepted = 0;
    for (size_t byte = 0; byte < length; ++byte) {
      memcpy(copy, image, SLOT_BYTES);
      copy[byte] ^= 0x04;
      bool ok = bootable(copy, SLOT_BYTES, SLOT_BYTES);
      /* Not checked: header bytes the bootloader does not validate either (flash mode, entry
       * address, pin settings, chip revision), the load addresses and, in a digest-less image,
       * the padding; with a digest everything is covered by it. */
      bool unchecked = (byte >= 2 && byte < 12) || (byte >= 14 && byte < 23) || byte == 24 ||
                       byte == 25 || byte == 26 || byte == 27 ||
                       (byte >= 24 + 8 + 0x200 && byte < 24 + 8 + 0x200 + 4);
      size_t checksum_at = 24 + 8 + 0x200 + 8 + 0x64 + (16 - (24 + 8 + 0x200 + 8 + 0x64) % 16) - 1;
      if (!digest && byte > 24 + 8 + 0x200 + 8 + 0x64 - 1 && byte < checksum_at)
        unchecked = true;
      if (digest)
        assert(!ok);
      else
        assert(ok == unchecked);
      rejected += !ok;
      accepted += ok;
    }
    assert(rejected > 600 && (digest ? accepted == 0 : accepted > 0));
    /* The digest flag switched on in an image without one: the digest is then missing. */
    if (!digest) {
      memcpy(copy, image, SLOT_BYTES);
      copy[23] = 1;
      assert(!bootable(copy, SLOT_BYTES, SLOT_BYTES));
    }
  }
  /* Erased flash, zeroes, a wrong chip, no segment, too many segments, a segment that runs past
   * the slot, a length that is not a multiple of four, a read error half-way. */
  memset(copy, 0xFF, SLOT_BYTES);
  assert(!bootable(copy, SLOT_BYTES, SLOT_BYTES));
  memset(copy, 0, SLOT_BYTES);
  assert(!bootable(copy, SLOT_BYTES, SLOT_BYTES));
  size_t length = build_image(image, 0x33, true);
  static const struct {
    size_t offset;
    uint8_t value;
  } broken[] = {{12, 5}, {13, 1}, {1, 0}, {1, 17}, {30, 0x10}, {28, 0x01}, {29, 0x08}};
  for (size_t i = 0; i < sizeof(broken) / sizeof(broken[0]); ++i) {
    memcpy(copy, image, SLOT_BYTES);
    copy[broken[i].offset] = broken[i].value;
    assert(!bootable(copy, SLOT_BYTES, SLOT_BYTES));
  }
  for (size_t available = 0; available < length; available += 7)
    assert(!bootable(image, available, SLOT_BYTES));
  assert(!bootable(image, SLOT_BYTES, 10));
  /* The identifier is where the firmware looks for it. */
  assert(image[BOOT_IMAGE_ID_OFFSET] == 0x33 && image[BOOT_IMAGE_ID_OFFSET + 7] == 0x33);
  puts("image check: checksum, digest and structure, every single-bit fault");
}

static void records(void) {
  boot_health_record_t in = {{1, 2, 3, 4, 5, 6, 7, 8}, {9, 10, 11, 12, 13, 14, 15, 16}, 3}, out;
  uint8_t bytes[BOOT_HEALTH_RECORD_BYTES], copy[BOOT_HEALTH_RECORD_BYTES];
  boot_health_record_encode(&in, bytes);
  assert(boot_health_record_decode(bytes, &out) && !memcmp(&in, &out, sizeof(in)));
  for (size_t bit = 0; bit < 8 * sizeof(bytes); ++bit) {
    memcpy(copy, bytes, sizeof(bytes));
    copy[bit / 8] ^= (uint8_t)(1u << (bit % 8));
    assert(!boot_health_record_decode(copy, &out));
  }
  memset(copy, 0xFF, sizeof(copy));
  assert(!boot_health_record_decode(copy, &out));
  memset(copy, 0, sizeof(copy));
  assert(!boot_health_record_decode(copy, &out));
  /* The CRC is the common CRC-32 (check value of "123456789"). */
  assert(boot_health_crc32("123456789", 9) == 0xCBF43926u);
  puts("record: round trip, every single-bit fault rejected");
}

static void plans(void) {
  uint8_t data[2 * SECTOR], first[32];
  boot_otadata_plan_t plan;
  /* The initial otadata of ESP-IDF: sequence 1 with CRC 0x4743989A. */
  entry(first, 1, 0xFFFFFFFFu);
  assert(le32(first + 28) == 0x4743989Au);
  static const uint32_t none = 0xFFFFFFFFu;
  static const uint32_t sequences[] = {0xFFFFFFFFu, 1, 2, 3, 4, 7, 8, 100, 101, 0x7FFFFFFF};
  static const uint32_t states[] = {0xFFFFFFFFu, 0, 1, 2, 3, 4};
  unsigned cases = 0;
  for (size_t a = 0; a < 10; ++a)
    for (size_t b = 0; b < 10; ++b)
      for (size_t sa = 0; sa < 6; ++sa)
        for (size_t sb = 0; sb < 6; ++sb)
          for (int damaged = 0; damaged < 3; ++damaged) {
            memset(data, 0xFF, sizeof(data));
            if (sequences[a] != none)
              entry(data, sequences[a], states[sa]);
            if (sequences[b] != none)
              entry(data + SECTOR, sequences[b], states[sb]);
            if (damaged)
              data[(damaged - 1) * SECTOR + 29] ^= 0x80; /* a CRC that does not match */
            /* The slot that is running is the one the plain rule selects: that is how it came
             * to run. */
            int runs = bootloader(data, false);
            assert(boot_otadata_selected(data, data + SECTOR, 2) ==
                   (entry_ok(data) || entry_ok(data + SECTOR) ? runs : -1));
            assert(
                boot_otadata_plan(data, data + SECTOR, 2, (unsigned)runs, (unsigned)!runs, &plan));
            assert(plan.sector < 2 && le32(plan.entry + 24) == none && entry_ok(plan.entry));
            /* Erased, half written, written: before the last step the unit still starts the
             * running slot, after it the target, under the plain rule and under ESP-IDF's. */
            uint8_t *sector = data + plan.sector * SECTOR;
            memset(sector, 0xFF, SECTOR);
            assert(bootloader(data, false) == runs);
            memcpy(sector, plan.entry, 20);
            assert(bootloader(data, false) == runs);
            memcpy(sector, plan.entry, 32);
            assert(bootloader(data, false) == !runs && bootloader(data, true) == !runs);
            assert(boot_otadata_selected(data, data + SECTOR, 2) == !runs);
            ++cases;
          }
  assert(cases == 10 * 10 * 6 * 6 * 3);
  /* Refused: one slot, the running slot as target, slots out of range, a sequence number at
   * the end of its range. */
  entry(data, 5, none);
  entry(data + SECTOR, 6, none);
  assert(!boot_otadata_plan(data, data + SECTOR, 1, 0, 0, &plan));
  assert(!boot_otadata_plan(data, data + SECTOR, 2, 1, 1, &plan));
  assert(!boot_otadata_plan(data, data + SECTOR, 2, 2, 0, &plan));
  assert(!boot_otadata_plan(data, data + SECTOR, 2, 0, 2, &plan));
  entry(data, 0xFFFFFFFDu, none);
  assert(!boot_otadata_plan(data, data + SECTOR, 2, 1, 0, &plan));
  /* More than two slots: the next sequence number that maps to the target. */
  entry(data, 4, none);
  entry(data + SECTOR, 9, none);
  assert(boot_otadata_plan(data, data + SECTOR, 3, 2, 0, &plan) && plan.sector == 0 &&
         le32(plan.entry) == 10);
  assert(boot_otadata_plan(data, data + SECTOR, 3, 2, 1, &plan) && le32(plan.entry) == 11);
  printf("otadata plan: %u states, each safe at every step\n", cases);
}

/* The owner asks for the other slot (docs/BOOT_HEALTH.md, "Back to the other image on
 * request"): only from a confirmed image, only to a bootable one, by the same otadata plan. */
/* The first start after the manufacturer's application, and no other. */
static void from_stock(void) {
  first_healthy();
  running = bootloader(otadata, false);
  boot_health_begin();
  boot_health_storage_ready();
  assert(boot_health_pending() && boot_health_from_stock());
  /* The same image again, still on trial: the original firmware did not run in between. */
  boot_health_begin();
  boot_health_storage_ready();
  assert(boot_health_pending() && !boot_health_from_stock());
  /* Confirmed. */
  first_healthy();
  assert(run().outcome == CONFIRMED && !boot_health_from_stock());
  boot_health_begin();
  boot_health_storage_ready();
  assert(!boot_health_pending() && !boot_health_from_stock());
  /* Sent to the manufacturer's application on request, and installed again from there. */
  assert(boot_health_select_other(true));
  first_healthy();
  boot_health_begin();
  boot_health_storage_ready();
  assert(boot_health_from_stock());
  /* On trial after an image of this project: an update, not a visit. */
  first_healthy();
  install(0, IMAGE_P, true);
  boot_health_begin();
  boot_health_storage_ready();
  assert(boot_health_pending() && !boot_health_from_stock());
}

static void on_request(void) {
  char version[33];
  result_t result;
  /* A confirmed first installation: the manufacturer's image is over there. */
  first_healthy();
  result = run();
  assert(result.outcome == CONFIRMED && result.image == IMAGE_A);
  /* The first start recorded what was beside it: the manufacturer's image. */
  uint8_t stock_id[BOOT_HEALTH_ID_BYTES];
  memset(stock_id, ids[STOCK], sizeof(stock_id));
  assert(stock_record.present && !memcmp(stock_record.id, stock_id, sizeof(stock_id)));
  assert(boot_health_other(version) == BOOT_HEALTH_OTHER_STOCK);
  /* Another project's image that is not the recorded one is not taken for it. */
  stock_record.id[0] ^= 1;
  assert(boot_health_other(version) == BOOT_HEALTH_OTHER_UNKNOWN);
  stock_record.present = false;
  assert(boot_health_other(version) == BOOT_HEALTH_OTHER_UNKNOWN);
  memcpy(stock_record.id, stock_id, sizeof(stock_id));
  stock_record.present = true;
  assert(!strcmp(version, "synthetic-stock?")); /* printable only */
  unsigned writes = otadata_writes;
  assert(boot_health_select_other(true));
  assert(otadata_writes == writes + 1 && bootloader(otadata, false) == 0);
  assert(!confirmed_is(IMAGE_A)); /* installed again from there, it is on trial again */
  result = run();                 /* which checks that the manufacturer's slot is as it was */
  assert(result.outcome == RETURNED && result.image == STOCK);
  /* A reset or a loss of power at every point of the selection: one of the two images starts. */
  int points = 0;
  for (int kind = RESET; kind <= POWER_LOST; ++kind)
    for (int at = 1;; ++at) {
      first_healthy();
      assert(run().outcome == CONFIRMED);
      fault_at = at;
      fault_kind = kind;
      int event = setjmp(unit);
      if (event == RAN) {
        assert(boot_health_select_other(true));
        event = RESET; /* the restart that follows the answer */
      }
      bool reached = fault_at == 0;
      fault_at = 0;
      if (event == POWER_LOST)
        lose_power(7);
      result = run();
      assert(result.outcome == RETURNED ? result.image == STOCK
                                        : result.outcome == CONFIRMED && result.image == IMAGE_A);
      if (!reached) {
        assert(result.outcome == RETURNED);
        break;
      }
      ++points;
    }
  assert(points >= 8);
  /* Nothing bootable over there: refused, nothing written. */
  first_healthy();
  run();
  install(0, NOTHING, false);
  writes = otadata_writes;
  assert(boot_health_other(version) == BOOT_HEALTH_OTHER_NONE && otadata_writes == writes);
  /* An image of this project over there: it starts on trial, and the reachability rule brings
   * the unit back when it cannot be reached; when it can, it is confirmed. */
  for (int reachable = 0; reachable < 2; ++reachable) {
    first_healthy();
    run();
    install(0, IMAGE_P, true);
    behaviour[IMAGE_P].healthy_at = reachable ? 5 : -1;
    assert(boot_health_other(version) == BOOT_HEALTH_OTHER_PREVIOUS && !strcmp(version, "0.9.0"));
    assert(boot_health_select_other(false));
    assert(confirmed_is(IMAGE_A)); /* so that P, reachable, is confirmed as an update */
    result = run();
    assert(result.outcome == CONFIRMED && result.image == (reachable ? IMAGE_P : IMAGE_A));
    assert(confirmed_is(reachable ? IMAGE_P : IMAGE_A));
    if (!reachable)
      assert(result.boots == BOOT_HEALTH_MAX_BOOTS + 1);
  }
  /* A kept image (nothing to go back to) is not judged on request either way. */
  fresh();
  install(0, NOTHING, false);
  behaviour[IMAGE_A].healthy_at = -1;
  result = run();
  assert(result.outcome == STAYED && boot_health_pending());
  writes = otadata_writes;
  assert(boot_health_other(version) == BOOT_HEALTH_OTHER_TRIAL && !version[0]);
  assert(!boot_health_select_other(true) && otadata_writes == writes);
  /* The rule itself. */
  boot_health_t state = {0};
  for (int pending = 0; pending < 2; ++pending)
    for (int bootable = 0; bootable < 2; ++bootable)
      for (int ours = 0; ours < 2; ++ours)
        for (int recorded = 0; recorded < 2; ++recorded) {
          state.pending = pending;
          assert(boot_health_core_other(&state, bootable, ours, recorded) ==
                 (pending     ? BOOT_HEALTH_OTHER_TRIAL
                  : !bootable ? BOOT_HEALTH_OTHER_NONE
                  : ours      ? BOOT_HEALTH_OTHER_PREVIOUS
                  : recorded  ? BOOT_HEALTH_OTHER_STOCK
                              : BOOT_HEALTH_OTHER_UNKNOWN));
        }
  printf("on request: the other slot, %d fault points\n", points);
}

/* A selection that fails, a bootloader that cannot be told, a record that cannot be cleared. */
static void failures_of_the_way_back(void) {
  /* otadata cannot be written: the image is not "kept", updates stay held off, and the
   * selection is tried again after BOOT_HEALTH_RETRY_SECONDS and at the next start. */
  first_unhealthy();
  otadata_write_fails = true;
  result_t result = run();
  assert(result.outcome == STAYED && result.image == IMAGE_A && boot_health_pending());
  assert(!boot_health_kept() && !strcmp(last_report, "trial-local"));
  assert(maintenance_blocked && releases == 0);
  assert(otadata_erases == 1 && otadata_writes == 0); /* the third start, at its deadline */
  result = run(); /* the next start: at once, and again BOOT_HEALTH_RETRY_SECONDS later */
  assert(result.outcome == STAYED && !boot_health_kept() && maintenance_blocked);
  assert(otadata_erases == 3 && otadata_writes == 0 && result.boots == 1);
  otadata_write_fails = false;
  result = run();
  assert(result.outcome == RETURNED && bootloader(otadata, false) == 0);
  /* A bootloader that keeps the image pending: not confirmed, and given up like any image that
   * does not become healthy. */
  first_healthy();
  entry(otadata + SECTOR, 2, ESP_OTA_IMG_PENDING_VERIFY);
  mark_fails = true;
  running = bootloader(otadata, false);
  boot_health_begin();
  boot_health_storage_ready();
  boot_health_evidence_t everything = {true, true, true, true, true, true, true};
  assert(boot_health_tick(&everything, 1) == BOOT_HEALTH_NOTHING && boot_health_pending());
  /* Nothing is missing, and the confirmation failed: on trial, not "confirmed". */
  assert(!strcmp(boot_health_report(), "trial-confirming") && !confirmed_is(IMAGE_A));
  first_healthy();
  entry(otadata + SECTOR, 2, ESP_OTA_IMG_PENDING_VERIFY);
  mark_fails = true;
  result = run();
  assert(result.outcome == RETURNED && acknowledged > 0 && !confirmed_is(IMAGE_A));
  assert(!strcmp(last_report, "trial-confirming"));
  /* Towards the stock firmware with a record that cannot be cleared: refused, nothing selected. */
  first_healthy();
  assert(run().outcome == CONFIRMED);
  record.store_fails = true;
  unsigned writes = otadata_writes;
  assert(!boot_health_select_other(true) && otadata_writes == writes);
  record.store_fails = false;
  /* With a selection that fails: refused, and the confirmation is written back. */
  otadata_write_fails = true;
  assert(!boot_health_select_other(true) && confirmed_is(IMAGE_A));
  otadata_write_fails = false;
  puts("failures of the way back: retried, held, not confirmed, refused");
}

/* ---------------------------------------------------------------- update steps */

/* The steps of each start, from the recorded sequence: start `n` (0-based) as [from, to). */
static int start_bounds(int n, int *from) {
  int seen = -1;
  for (int i = 0; i < step_count; ++i)
    if (steps[i] == STEP_START && ++seen == n) {
      int end = i + 1;
      while (end < step_count && steps[end] != STEP_START)
        ++end;
      *from = i + 1;
      return end;
    }
  return -1;
}
static int starts_recorded(void) {
  int n = 0;
  for (int i = 0; i < step_count; ++i)
    n += steps[i] == STEP_START;
  return n;
}
static bool any_step(int value) {
  for (int i = 0; i < step_count; ++i)
    if (steps[i] == value)
      return true;
  return false;
}
/* A trial start shows 51 first, then only steps of 51..100 that never go down while nothing
 * fails, and at most one end, last. */
static void check_trial_start(int n, bool monotonic) {
  int from, to = start_bounds(n, &from);
  assert(to > from && steps[from] == UPDATE_STEP_STARTED);
  for (int i = from; i < to; ++i) {
    if (steps[i] == STEP_END) {
      assert(i == to - 1 && i > from &&
             (steps[i - 1] == UPDATE_STEP_DONE || steps[i - 1] == UPDATE_STEP_KEPT));
      continue;
    }
    assert(steps[i] >= UPDATE_STEP_STARTED && steps[i] <= UPDATE_STEP_DONE);
    if (monotonic && i > from)
      assert(steps[i] > steps[i - 1]);
  }
}

static void update_steps(void) {
  result_t result;
  int from, to;

  /* Stock to ours: the first number the MCU gets from us is 51, and the start ends at 100. */
  /* Working at 3 s, an address at 8 s, the owner's request at 12 s. */
  first_healthy();
  behaviour[IMAGE_A].healthy_at = 3;
  behaviour[IMAGE_A].addressed_at = 8;
  behaviour[IMAGE_A].answered_at = 12;
  result = run();
  assert(result.outcome == CONFIRMED && starts_recorded() == 1 && last_confirm_tick == 12);
  check_trial_start(0, true);
  to = start_bounds(0, &from);
  assert(to - from == 8 && steps[from + 1] == UPDATE_STEP_MAC_OK &&
         steps[from + 2] == UPDATE_STEP_MATTER && steps[from + 3] == UPDATE_STEP_WIFI_STARTED &&
         steps[from + 4] == UPDATE_STEP_CONNECTING && steps[from + 5] == UPDATE_STEP_WAITING_OWNER);
  assert(steps[to - 2] == UPDATE_STEP_DONE && steps[to - 1] == STEP_END);
  /* The next, normal start of the confirmed image shows no update at all. */
  step_count = 0;
  result = run();
  assert(result.outcome == CONFIRMED && step_count == 1 && steps[0] == STEP_START);

  /* An update of ours on a unit with no network: no address is asked for, and it ends at 100. */
  update_unaddressed();
  behaviour[IMAGE_A].no_network = behaviour[IMAGE_A].no_lan = true;
  result = run();
  assert(result.outcome == CONFIRMED && result.image == IMAGE_A);
  check_trial_start(0, true);
  assert(!any_step(UPDATE_STEP_CONNECTING) && !any_step(UPDATE_STEP_CONNECTED) &&
         any_step(UPDATE_STEP_DONE));

  /* A first installation with no network: never 100; every start shows 51 again, and the unit
   * goes back to the stock firmware. */
  first_unconfigured();
  result = run();
  assert(result.outcome == RETURNED && starts_recorded() == BOOT_HEALTH_MAX_BOOTS);
  for (int n = 0; n < BOOT_HEALTH_MAX_BOOTS; ++n)
    check_trial_start(n, true);
  assert(!any_step(UPDATE_STEP_DONE) && !any_step(STEP_END) && any_step(UPDATE_STEP_WORKING));

  /* The base MAC's CRC fails: 51, 52 at every start, never anything after 52 and never 100; the
   * start aborts as before, and after three the unit goes back. */
  first_healthy();
  behaviour[IMAGE_A].mac_crc = true;
  result = run();
  assert(result.outcome == RETURNED && starts_recorded() == BOOT_HEALTH_MAX_BOOTS + 1);
  for (int n = 0; n < BOOT_HEALTH_MAX_BOOTS; ++n) {
    to = start_bounds(n, &from);
    assert(to - from == 2 && steps[from] == UPDATE_STEP_STARTED &&
           steps[from + 1] == UPDATE_STEP_MAC_CRC_ERROR);
  }
  /* The fourth start gives the unit back before the UART exists: nothing is shown. */
  to = start_bounds(BOOT_HEALTH_MAX_BOOTS, &from);
  assert(to == from);
  assert(!any_step(UPDATE_STEP_DONE) && !any_step(STEP_END));

  /* The same unit with an image that uses such a MAC (CONFIG_ESP_MAC_IGNORE_MAC_CRC_ERROR): the
   * start goes on and is confirmed, 52 stands where 55 would, and 55 is never shown. */
  first_healthy();
  behaviour[IMAGE_A].mac_crc = true;
  test_mac_crc_ignored = true;
  result = run();
  test_mac_crc_ignored = false;
  assert(result.outcome == CONFIRMED && starts_recorded() == 1);
  check_trial_start(0, true);
  to = start_bounds(0, &from);
  assert(steps[from + 1] == UPDATE_STEP_MAC_CRC_ERROR && !any_step(UPDATE_STEP_MAC_OK));
  assert(steps[to - 2] == UPDATE_STEP_DONE && steps[to - 1] == STEP_END);

  /* Kept with nothing to go back to: 97, then the network's state; never 100. */
  first_unconfigured();
  install(0, NOTHING, false);
  result = run();
  assert(!any_step(UPDATE_STEP_DONE) && any_step(UPDATE_STEP_KEPT));
  for (int n = 0; n < starts_recorded(); ++n)
    check_trial_start(n, false);
  to = start_bounds(starts_recorded() - 1, &from);
  assert(steps[to - 2] == UPDATE_STEP_KEPT && steps[to - 1] == STEP_END);

  /* With a fault at every point of a healthy first installation, every start still begins at 51
   * and nothing but a confirmed start shows 100. */
  int points = with_every_fault(first_healthy, check_first_healthy);
  printf("update steps: stock to ours, update with no network, first installation with no "
         "network, MAC CRC error, kept; %d fault points\n",
         points);
}

int main(void) {
  records();
  images();
  plans();
  rule();
  alone_at_start();
  scenarios();
  reachability();
  from_stock();
  on_request();
  failures_of_the_way_back();
  update_steps();
  puts("boot health: state machine, image check and slot selection pass (model unit)");
  return 0;
}
