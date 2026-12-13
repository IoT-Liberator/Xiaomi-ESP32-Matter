#include "autocurve_store.h"
#include "nvs.h"
#include "storage_map.h"
#include <string.h>

#define NAMESPACE "autocurve"
static const char *const keys[2] = {"state_a", "state_b"};
#define SKIP_KEY "su_skip"

/* One record: true with `*valid` set as found; false for an error that is not "absent" or "not
 * a record". */
static bool read_record(nvs_handle_t handle, unsigned index, bool *valid,
                        autocurve_record_t *record) {
  char text[AUTOCURVE_TEXT_MAX];
  size_t size = sizeof(text);
  esp_err_t err = nvs_get_str(handle, keys[index], text, &size);
  *valid = false;
  if (err == ESP_ERR_NVS_NOT_FOUND || err == ESP_ERR_NVS_TYPE_MISMATCH ||
      err == ESP_ERR_NVS_INVALID_LENGTH)
    return true;
  if (err != ESP_OK)
    return false;
  *valid = size <= sizeof(text) && memchr(text, 0, size) && autocurve_decode(text, record);
  return true;
}

static bool read_both(autocurve_store_t *store) {
  nvs_handle_t handle;
  esp_err_t err = nvs_open_from_partition(storage_map_nvs_label(STORAGE_SYSTEM), NAMESPACE,
                                          NVS_READONLY, &handle);
  store->valid[0] = store->valid[1] = false;
  if (err == ESP_ERR_NVS_NOT_FOUND)
    return true;
  if (err != ESP_OK)
    return false;
  bool ok = read_record(handle, 0, &store->valid[0], &store->record[0]) &&
            read_record(handle, 1, &store->valid[1], &store->record[1]);
  nvs_close(handle);
  if (!ok)
    store->valid[0] = store->valid[1] = false;
  return ok;
}

bool autocurve_store_load(autocurve_store_t *store, autocurve_state_t *state) {
  memset(store, 0, sizeof(*store));
  if (!read_both(store))
    return false;
  int current =
      autocurve_pick(store->valid[0], &store->record[0], store->valid[1], &store->record[1]);
  if (current < 0)
    autocurve_defaults(state);
  else
    *state = store->record[current].state;
  return true;
}

static autocurve_store_result_t classify(esp_err_t err) {
  return err == ESP_OK                         ? AUTOCURVE_STORE_OK
         : err == ESP_ERR_NVS_NOT_ENOUGH_SPACE ? AUTOCURVE_STORE_NO_SPACE
                                               : AUTOCURVE_STORE_FAULT;
}

static autocurve_store_result_t write(autocurve_store_t *store, const autocurve_state_t *state) {
  if (store->degraded)
    return AUTOCURVE_STORE_DEGRADED;
  int current =
      autocurve_pick(store->valid[0], &store->record[0], store->valid[1], &store->record[1]);
  int slot = current == 0 ? 1 : 0;
  autocurve_record_t next = {current < 0 ? 1u : store->record[current].gen + 1u, *state};
  char text[AUTOCURVE_TEXT_MAX];
  if (!autocurve_encode(&next, text, sizeof(text)))
    return AUTOCURVE_STORE_FAULT; /* a state outside its domains is a program error */
  nvs_handle_t handle;
  esp_err_t err = nvs_open_from_partition(storage_map_nvs_label(STORAGE_SYSTEM), NAMESPACE,
                                          NVS_READWRITE, &handle);
  if (err == ESP_OK) {
    err = nvs_set_str(handle, keys[slot], text);
    if (err == ESP_OK)
      err = nvs_commit(handle);
    nvs_close(handle);
  }
  autocurve_store_result_t result = classify(err);
  if (result == AUTOCURVE_STORE_OK) {
    store->valid[slot] = true;
    store->record[slot] = next;
  } else if (result == AUTOCURVE_STORE_FAULT) {
    store->degraded = true;
  }
  return result;
}

autocurve_store_result_t autocurve_store_commit(autocurve_store_t *store,
                                                const autocurve_state_t *state) {
  return write(store, state);
}

autocurve_store_result_t autocurve_store_reset(autocurve_store_t *store) {
  if (store->degraded)
    return AUTOCURVE_STORE_DEGRADED;
  /* Unreadable records count as absent here: the default record then takes generation 1 or the
   * one after the newest readable record. */
  if (!read_both(store))
    store->valid[0] = store->valid[1] = false;
  autocurve_state_t defaults;
  autocurve_defaults(&defaults);
  return write(store, &defaults);
}

bool autocurve_store_skip_write(const autocurve_store_t *store, const char *version) {
  if (store->degraded || !version || !version[0] || strlen(version) >= AUTOCURVE_SKIP_MAX)
    return false;
  nvs_handle_t handle;
  if (nvs_open_from_partition(storage_map_nvs_label(STORAGE_SYSTEM), NAMESPACE, NVS_READWRITE,
                              &handle) != ESP_OK)
    return false;
  bool ok = nvs_set_str(handle, SKIP_KEY, version) == ESP_OK && nvs_commit(handle) == ESP_OK;
  nvs_close(handle);
  return ok;
}

bool autocurve_store_skip_take(char version[AUTOCURVE_SKIP_MAX]) {
  version[0] = 0;
  nvs_handle_t handle;
  esp_err_t err = nvs_open_from_partition(storage_map_nvs_label(STORAGE_SYSTEM), NAMESPACE,
                                          NVS_READONLY, &handle);
  if (err == ESP_ERR_NVS_NOT_FOUND)
    return true;
  if (err != ESP_OK)
    return false;
  size_t size = AUTOCURVE_SKIP_MAX;
  err = nvs_get_str(handle, SKIP_KEY, version, &size);
  nvs_close(handle);
  if (err != ESP_OK || !memchr(version, 0, AUTOCURVE_SKIP_MAX))
    version[0] = 0;
  if (err == ESP_ERR_NVS_NOT_FOUND)
    return true;
  /* Present, readable or not: consumed, so it never applies to a later boot. Opened for writing
   * only now: opening an absent namespace for writing creates it. */
  if (nvs_open_from_partition(storage_map_nvs_label(STORAGE_SYSTEM), NAMESPACE, NVS_READWRITE,
                              &handle) == ESP_OK) {
    if (nvs_erase_key(handle, SKIP_KEY) == ESP_OK)
      (void)nvs_commit(handle);
    nvs_close(handle);
  }
  return err == ESP_OK;
}
