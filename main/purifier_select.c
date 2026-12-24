#include "purifier_select.h"
#include "purifier_profile.h"
#include "stock_records.h"
#include "storage_map.h"
#include <esp_log.h>
#include <esp_system.h>
#include <nvs.h>
#include <string.h>

#define KEY "kind" /* in the namespace of main/purifier_settings.cpp */

static bool store(uint8_t id) {
  nvs_handle_t handle;
  if (nvs_open("purifier", NVS_READWRITE, &handle) != ESP_OK)
    return false;
  bool ok = nvs_set_u8(handle, KEY, id) == ESP_OK && nvs_commit(handle) == ESP_OK;
  nvs_close(handle);
  return ok;
}
static uint8_t stored(void) {
  nvs_handle_t handle;
  uint8_t id = PURIFIER_ID_UNKNOWN;
  if (nvs_open("purifier", NVS_READONLY, &handle) != ESP_OK)
    return id;
  if (nvs_get_u8(handle, KEY, &id) != ESP_OK || id >= PURIFIER_IDS)
    id = PURIFIER_ID_UNKNOWN;
  nvs_close(handle);
  return id;
}
static bool read_stock(void *context, uint32_t offset, void *data, size_t size) {
  (void)context;
  return storage_map_stock_records_read(offset, data, size) == ESP_OK;
}
static uint8_t original(void) {
  stock_records_t records;
  uint8_t id = PURIFIER_ID_MB3;
  for (; id < PURIFIER_IDS; ++id)
    if (stock_records_parse(read_stock, NULL, STOCK_RECORDS_BYTES, purifier_products[id].model,
                            &records) &&
        records.model)
      break;
  /* The records also carry the token and the Wi-Fi password. */
  memset(&records, 0, sizeof records);
  __asm__ volatile("" : : "r"(&records) : "memory");
  return id < PURIFIER_IDS ? id : PURIFIER_ID_UNKNOWN;
}

void purifier_select(void) {
  uint8_t id = stored();
  if (id == PURIFIER_ID_UNKNOWN) {
    id = original();
    if (id != PURIFIER_ID_UNKNOWN && !store(id))
      ESP_LOGW("model", "The model could not be stored");
  }
  purifier_id = id;
  if (id == PURIFIER_ID_UNKNOWN)
    ESP_LOGE("model", "Unknown model: waiting for the controller to name it");
}

void purifier_select_correct(void) {
  uint8_t id = purifier_contradicted();
  if (id == PURIFIER_ID_UNKNOWN || !store(id))
    return;
  ESP_LOGE("model", "The controller is a %s: restarting", purifier_products[id].model);
  esp_restart();
}
