/* How the image for all five purifiers finds its model (main/purifier_select.c). */
#include "purifier_profile.h"
#include "purifier_select.h"
#include "stock_records.h"
#include "storage_map.h"
#include <assert.h>
#include <esp_system.h>
#include <nvs.h>
#include <stdio.h>
#include <string.h>

static int kind = -1; /* the stored model; -1: no such key */
static bool nvs_broken, flash_broken;
static unsigned writes, restarts;
static const char *original; /* the model in the original firmware's settings */

esp_err_t nvs_open(const char *space, int mode, nvs_handle_t *handle) {
  assert(!strcmp(space, "purifier"));
  *handle = mode;
  return nvs_broken ? -1 : ESP_OK;
}
esp_err_t nvs_get_u8(nvs_handle_t handle, const char *key, uint8_t *value) {
  (void)handle;
  assert(!strcmp(key, "kind"));
  if (kind < 0)
    return -1;
  *value = (uint8_t)kind;
  return ESP_OK;
}
esp_err_t nvs_set_u8(nvs_handle_t handle, const char *key, uint8_t value) {
  assert(handle == NVS_READWRITE && !strcmp(key, "kind"));
  kind = value;
  ++writes;
  return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t handle) { return handle == NVS_READWRITE ? ESP_OK : -1; }
void nvs_close(nvs_handle_t handle) { (void)handle; }
void esp_restart(void) { ++restarts; }
int storage_map_stock_records_read(uint32_t offset, void *data, size_t size) {
  (void)offset;
  (void)data;
  (void)size;
  return 0;
}
bool stock_records_parse(stock_records_read_t read, void *context, uint32_t size, const char *model,
                         stock_records_t *out) {
  char byte;
  memset(out, 0, sizeof *out);
  assert(size == STOCK_RECORDS_BYTES && read(context, 0, &byte, 1));
  out->model = original && !strcmp(model, original);
  return !flash_broken;
}
static uint8_t start(int stored, const char *name) {
  kind = stored;
  original = name;
  writes = 0;
  purifier_id = 0xEE;
  purifier_select();
  return purifier_id;
}

int main(void) {
  static const char *const names[] = {"zhimi.airpurifier.mb3", "zhimi.airp.meb1", "zhimi.airp.mb5",
                                      "zhimi.airp.vb4", "zhimi.airpurifier.za1"};
  for (uint8_t i = 0; i < 5; ++i) {
    assert(purifier_id_of(names[i]) == i + 1);
    /* First start after the original firmware: found there and stored. */
    assert(start(-1, names[i]) == i + 1 && kind == i + 1 && writes == 1);
    /* Later starts: from the stored value alone. */
    assert(start(i + 1, NULL) == i + 1 && writes == 0);
  }
  /* The stored model wins: a controller corrected it after the original settings were written. */
  assert(start(PURIFIER_ID_MB3, "zhimi.airp.vb4") == PURIFIER_ID_MB3);
  /* No source, another product, a damaged value and unreadable flash: no guess is made. */
  assert(start(-1, NULL) == PURIFIER_ID_UNKNOWN && writes == 0);
  assert(start(-1, "mijia.vacuum.v2") == PURIFIER_ID_UNKNOWN);
  assert(start(77, NULL) == PURIFIER_ID_UNKNOWN);
  assert(start(77, "zhimi.airp.vb4") == PURIFIER_ID_VB4 && kind == PURIFIER_ID_VB4);
  flash_broken = true;
  assert(start(-1, "zhimi.airp.vb4") == PURIFIER_ID_UNKNOWN);
  flash_broken = false;
  assert(!*MIOT_PRODUCT_MODEL || purifier_id != PURIFIER_ID_UNKNOWN);

  /* The controller names itself. The same model changes nothing, another device neither. */
  assert(start(-1, NULL) == PURIFIER_ID_UNKNOWN);
  purifier_select_correct();
  purifier_announced(purifier_id_of("mijia.vacuum.v2"));
  purifier_select_correct();
  assert(!restarts && kind == -1);
  purifier_announced(PURIFIER_ID_VB4);
  purifier_select_correct();
  assert(restarts == 1 && kind == PURIFIER_ID_VB4);
  assert(start(kind, NULL) == PURIFIER_ID_VB4);
  purifier_select_correct();
  assert(restarts == 1);
  /* Without storage there is no restart, or the unit would restart for ever. */
  assert(start(PURIFIER_ID_MB3, NULL) == PURIFIER_ID_MB3);
  nvs_broken = true;
  purifier_select_correct();
  assert(restarts == 1 && kind == PURIFIER_ID_MB3);
  puts("purifier_select_test: ok");
}
