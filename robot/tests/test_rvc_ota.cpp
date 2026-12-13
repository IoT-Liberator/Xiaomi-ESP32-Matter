// The same boot_health.c, core and RVC adapter that run in the broker firmware.
// This fixture models SDK signature decisions, RTC, NVS and two synthetic slots.
#include "boot_health.h"
#include "matter_rvc.h"
#include "robot_link.h"
#include "rvc_ota.h"
#include "rvc_stock.h"
#include "wifi_broker_platform.h"
#include "xiaomi_services.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <openssl/evp.h>
extern "C" {
#include "miot_uart.h"
#include "rvc_ota_boot_host.h"
}

namespace {
const esp_partition_t slots[2] = {{0, 0x10, 0x10000, 0x160000, 4096},
                                  {0, 0x11, 0x170000, 0x160000, 4096}};
esp_app_desc_t images[2];
int running, selected;
bool valid[2], fail_select, read_fault, fail_ack;
enum class Stock { Off, Exact, LastByteChanged, ReadError };
Stock stock;
bool stock_read_failed;
unsigned starts, checks, selections, acknowledgments, failed_applies;
esp_ota_img_states_t app_state;
uint8_t journal[BOOT_HEALTH_RECORD_BYTES];
bool persisted, blocked, leased, local_ready, synced, network, addressed, fabric, window, lan,
    answered;
uint16_t observed;
constexpr uint16_t required =
    RVC_HAVE_STATUS | RVC_HAVE_FAULT | RVC_HAVE_BATTERY | RVC_HAVE_CHARGING;
void initialize() {
  size_t bytes;
  void *rtc = boot_health_test_retained(&bytes);
  memset(rtc, 0, bytes);
  persisted = blocked = leased = fail_select = read_fault = fail_ack = false;
  starts = checks = selections = acknowledgments = failed_applies = 0;
  running = selected = 0;
  stock = Stock::Off;
  stock_read_failed = false;
  for (int i = 0; i < 2; ++i) {
    valid[i] = true;
    images[i] = {};
    images[i].magic_word = ESP_APP_DESC_MAGIC_WORD;
    images[i].app_elf_sha256[0] = i + 1;
    strcpy(images[i].version, i ? "0.1.1" : "0.1.0");
    strcpy(images[i].project_name, "robot_rvc_matter");
  }
  local_ready = synced = network = addressed = fabric = true;
  lan = answered = window = false;
  observed = required;
}
void boot(int slot) {
  running = selected = slot;
  app_state = ESP_OTA_IMG_PENDING_VERIFY;
  rvc_ota_begin();
  rvc_ota_storage_ready();
  assert(rvc_ota_configure());
}
void confirm_first() {
  initialize();
  boot(0);
  assert(blocked && rvc_ota_busy());
  rvc_ota_tick(0);
  assert(!blocked && !rvc_ota_busy());
  assert(!strcmp(boot_health_report(), "confirmed") && persisted);
  assert(app_state == ESP_OTA_IMG_VALID);
}
} // namespace

const esp_partition_t *esp_ota_get_running_partition() { return slots + running; }
const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *) {
  return slots + (1 - running);
}
const esp_partition_t *esp_ota_get_boot_partition() { return slots + selected; }
const esp_app_desc_t *esp_app_get_description() { return images + running; }
int esp_ota_get_partition_description(const esp_partition_t *slot, esp_app_desc_t *out) {
  if (read_fault)
    return ESP_FAIL;
  *out = images[slot - slots];
  return ESP_OK;
}
int esp_image_verify(int mode, const esp_partition_pos_t *position, esp_image_metadata_t *) {
  assert(mode == ESP_IMAGE_VERIFY_SILENT && position->offset == slots[1 - running].address &&
         position->size == slots[1 - running].size);
  ++checks;
  return valid[1 - running] ? ESP_OK : ESP_FAIL;
}
int esp_ota_set_boot_partition(const esp_partition_t *target) {
  assert(target == slots + (1 - running));
  ++selections;
  if (fail_select || !valid[1 - running])
    return ESP_FAIL;
  selected = 1 - running;
  return ESP_OK;
}
void vTaskDelay(unsigned ticks) { assert(ticks == 1); }
int esp_partition_read(const esp_partition_t *slot, size_t offset, void *out, size_t size) {
  if (read_fault)
    return ESP_FAIL;
  if (stock != Stock::Off) {
    // Serve only the application, excluding the signature and the unused tail of the slot.
    assert(slot == slots + 1 && offset <= RVC_STOCK_SIZE && size <= RVC_STOCK_SIZE - offset);
    constexpr size_t fault = RVC_STOCK_SIZE / 2;
    if (stock == Stock::ReadError && offset <= fault && fault < offset + size) {
      stock_read_failed = true;
      return ESP_FAIL;
    }
    auto *bytes = static_cast<uint8_t *>(out);
    for (size_t i = 0; i < size; ++i) {
      const size_t n = offset + i;
      bytes[i] = static_cast<uint8_t>(0xe9 ^ n ^ (n >> 8) ^ (n >> 16));
      if (stock == Stock::LastByteChanged && n == RVC_STOCK_SIZE - 1)
        bytes[i] ^= 1;
    }
    return ESP_OK;
  }
  const auto &image = images[slot - slots];
  if (!offset) {
    memset(out, image.magic_word ? 0xe9 : 0xff, size);
  } else if (offset == BOOT_IMAGE_ID_OFFSET && size == BOOT_HEALTH_ID_BYTES) {
    memcpy(out, image.app_elf_sha256, size);
  } else if (offset == BOOT_IMAGE_VERSION_OFFSET && size == 32) {
    memcpy(out, image.version, size);
  } else {
    return ESP_FAIL;
  }
  return ESP_OK;
}
int esp_ota_get_state_partition(const esp_partition_t *, int *state) {
  *state = app_state;
  return ESP_OK;
}
int esp_ota_mark_app_valid_cancel_rollback() {
  ++acknowledgments;
  if (fail_ack)
    return ESP_FAIL;
  app_state = ESP_OTA_IMG_VALID;
  return ESP_OK;
}
int nvs_open(const char *space, int, nvs_handle_t *handle) {
  assert(!strcmp(space, "boot_health"));
  *handle = 1;
  return ESP_OK;
}
int nvs_get_blob(nvs_handle_t, const char *name, void *out, size_t *size) {
  if (!persisted)
    return ESP_ERR_NVS_NOT_FOUND;
  assert(!strcmp(name, "state") && *size == sizeof(journal));
  memcpy(out, journal, *size);
  return ESP_OK;
}
int nvs_set_blob(nvs_handle_t, const char *name, const void *value, size_t size) {
  assert(!strcmp(name, "state") && size == sizeof(journal));
  memcpy(journal, value, size);
  persisted = true;
  return ESP_OK;
}
int nvs_commit(nvs_handle_t) { return ESP_OK; }
void nvs_close(nvs_handle_t) {}
void esp_restart() { ++starts; }
void boot_health_test_warning(const char *, ...) {}
void miot_uart_maintenance_blocked(bool state) { blocked = state; }
bool miot_uart_update_leased() { return leased; }
bool matter_ota_configure() { return true; }
void matter_ota_image_checked(bool) {}
void matter_ota_apply_failed() { ++failed_applies; }
void robot_link_snapshot(rvc_miot_t *snapshot) { snapshot->have = observed; }
bool robot_link_desynchronized() { return !synced; }
bool wifi_broker_boot_ready() { return local_ready; }
bool wifi_broker_network_configured() { return network; }
bool wifi_broker_station_addressed() { return addressed; }
bool matter_rvc_commissioned() { return fabric; }
bool matter_rvc_window_open() { return window; }
bool xiaomi_lan_serving() { return lan; }
bool xiaomi_lan_answered() { return answered; }

int main() {
  confirm_first();
  leased = blocked = true;
  rvc_ota_tick(1);
  assert(leased && blocked && rvc_ota_busy());
  rvc_ota_apply_failed();
  assert(failed_applies == 1);

  initialize();
  boot(0);
  for (unsigned missing : {RVC_HAVE_BATTERY, RVC_HAVE_CHARGING, RVC_HAVE_STATUS, RVC_HAVE_FAULT}) {
    observed = required & ~missing;
    rvc_ota_tick(1);
    assert(!strcmp(boot_health_report(), "trial-local") && blocked);
  }
  observed = required;
  synced = false;
  rvc_ota_tick(2);
  assert(boot_health_pending());
  synced = true;
  local_ready = false;
  rvc_ota_tick(3);
  assert(boot_health_pending());
  local_ready = true;
  addressed = false;
  rvc_ota_tick(4);
  assert(!strcmp(boot_health_report(), "trial-network"));
  addressed = true;
  fabric = false;
  lan = true;
  rvc_ota_tick(5);
  assert(!strcmp(boot_health_report(), "trial-request"));
  answered = true;
  fail_ack = true;
  rvc_ota_tick(6);
  assert(boot_health_pending() && blocked);
  fail_ack = false;
  rvc_ota_tick(7);
  assert(!boot_health_pending() && !blocked);

  initialize();
  fabric = false;
  window = true;
  boot(0);
  rvc_ota_tick(1);
  assert(!boot_health_pending());

  // Three failed starts of signed B should restore confirmed A. No raw writes
  // to otadata are available to this fixture. The SDK makes the selection.
  confirm_first();
  observed = 0;
  for (unsigned n = 1; n <= BOOT_HEALTH_MAX_BOOTS; ++n) {
    boot(1);
    unsigned before = starts;
    rvc_ota_tick(BOOT_HEALTH_LOCAL_SECONDS - 1);
    assert(starts == before && selected == 1);
    rvc_ota_tick(BOOT_HEALTH_LOCAL_SECONDS);
    assert(starts == n);
  }
  assert(selected == 0 && checks && selections == 1);
  boot(0);
  assert(!boot_health_pending() && app_state == ESP_OTA_IMG_VALID && acknowledgments == 2);

  // The other slot is never treated as empty after an I/O failure, wrong
  // project or failed SDK signature verification.
  char version[33];
  assert(boot_health_other(version) == BOOT_HEALTH_OTHER_PREVIOUS && !strcmp(version, "0.1.1"));
  read_fault = true;
  assert(boot_health_other(version) == BOOT_HEALTH_OTHER_UNKNOWN);
  read_fault = false;
  valid[1] = false;
  assert(boot_health_other(version) == BOOT_HEALTH_OTHER_UNKNOWN);
  valid[1] = true;
  strcpy(images[1].project_name, "another_product");
  assert(boot_health_other(version) == BOOT_HEALTH_OTHER_UNKNOWN);
  images[1].magic_word = 0;
  assert(boot_health_other(version) == BOOT_HEALTH_OTHER_NONE);

  // The host substitutes only the reference digest. The production streaming
  // SHA-256 path must include the last byte in the final partial block.
  initialize();
  strcpy(images[1].project_name, "another_product");
  stock = Stock::Exact;
  boot(0);
  assert(boot_health_kept() && !boot_health_may_return());
  assert(boot_health_other(version) == BOOT_HEALTH_OTHER_TRIAL);
  rvc_ota_tick(0);
  assert(boot_health_other(version) == BOOT_HEALTH_OTHER_STOCK && !strcmp(version, "2.0.8"));
  stock = Stock::LastByteChanged;
  assert(boot_health_other(version) == BOOT_HEALTH_OTHER_UNKNOWN && !version[0]);
  stock = Stock::ReadError;
  assert(boot_health_other(version) == BOOT_HEALTH_OTHER_UNKNOWN && !version[0]);
  assert(stock_read_failed);
  stock = Stock::Exact;
  assert(boot_health_other(version) == BOOT_HEALTH_OTHER_STOCK && !strcmp(version, "2.0.8"));
  assert(!selections && !starts);
  puts("RVC synthetic stock fingerprint passed (exact match, last byte mismatch, read error)");

  confirm_first();
  valid[0] = false;
  boot(1);
  assert(boot_health_kept() && !boot_health_may_return());
  rvc_ota_fail();
  assert(!starts && !selections && selected == 1);

  // A second copy of this unconfirmed image cannot recover the first.
  initialize();
  images[1] = images[0];
  observed = 0;
  boot(0);
  rvc_ota_tick(BOOT_HEALTH_LOCAL_SECONDS);
  assert(!starts && !selections && !acknowledgments && boot_health_kept());
  assert(!boot_health_may_return() && !blocked && !rvc_ota_busy());
  assert(!strcmp(boot_health_report(), "kept-local"));
  observed = required;
  rvc_ota_tick(BOOT_HEALTH_LOCAL_SECONDS + 1);
  assert(!boot_health_pending() && acknowledgments == 1);

  // Once confirmed, an owner still sees a verified duplicate and can select it.
  assert(boot_health_other(version) == BOOT_HEALTH_OTHER_PREVIOUS && !strcmp(version, "0.1.0"));
  valid[1] = false;
  assert(boot_health_other(version) == BOOT_HEALTH_OTHER_UNKNOWN);
  valid[1] = true;
  assert(boot_health_select_other(false) && selected == 1 && selections == 1);

  // Same version string, distinct ELF identity: the verified fallback still works.
  confirm_first();
  strcpy(images[1].version, images[0].version);
  observed = 0;
  for (unsigned n = 0; n < BOOT_HEALTH_MAX_BOOTS; ++n) {
    boot(1);
    rvc_ota_tick(BOOT_HEALTH_LOCAL_SECONDS);
  }
  assert(starts == BOOT_HEALTH_MAX_BOOTS && selections == 1 && selected == 0);

  // The early path also decides before storage is ready.
  initialize();
  images[1] = images[0];
  for (unsigned n = 0; n <= BOOT_HEALTH_MAX_BOOTS; ++n)
    rvc_ota_begin();
  assert(!starts && !selections && !persisted);
  puts("RVC duplicate trial: no rollback to self at the deadline or before NVS");

  // If selecting A fails, the trial remains active until a checked retry.
  confirm_first();
  fail_select = true;
  observed = 0;
  for (unsigned n = 0; n < BOOT_HEALTH_MAX_BOOTS; ++n) {
    boot(1);
    rvc_ota_fail();
  }
  assert(boot_health_may_return() && rvc_ota_busy() && selected == 1 && selections == 1);
  fail_select = false;
  rvc_ota_tick(BOOT_HEALTH_RETRY_SECONDS);
  assert(selected == 0 && selections == 2);
  puts("RVC boot health: confirmation, lease, three failed B starts, verified return to A, "
       "selection retry and foreign/unsigned slot preservation passed (SDK test doubles)");
}
