#include "matter_storage_guard.h"
#include "storage_map.h"
#include <nvs.h>
#include <stdatomic.h>
#include <stdio.h>

static atomic_uint fabric_count = MATTER_STORE_MAX_FABRICS;

void matter_storage_set_fabrics(unsigned fabrics) { atomic_store(&fabric_count, fabrics); }

bool matter_storage_read(matter_store_state_t *state, size_t *available) {
  nvs_stats_t stats = {0};
  if (nvs_get_stats(storage_map_nvs_label(STORAGE_MATTER_KVS), &stats) != ESP_OK ||
      stats.total_entries < 2 * MATTER_STORE_PAGE_ENTRIES)
    return false;
  state->pages = (unsigned)(stats.total_entries / MATTER_STORE_PAGE_ENTRIES);
  state->fabrics = atomic_load(&fabric_count);
  *available = stats.available_entries;
  return true;
}

bool matter_storage_room_for_fabric(void) {
  matter_store_state_t state;
  size_t available;
  return matter_storage_read(&state, &available) && matter_store_admit_fabric(&state, available);
}

bool matter_storage_room_for_update(unsigned acl_entries) {
  matter_store_state_t state;
  size_t available;
  return matter_storage_read(&state, &available) &&
         matter_store_admit_update(&state, available, acl_entries);
}

bool matter_storage_room_for_commit(void) {
  matter_store_state_t state;
  size_t available;
  return matter_storage_read(&state, &available) && matter_store_admit_commit(&state, available);
}

/* Fabrics on flash, by their metadata records (f/<index>/m): what the fabric table will load.
 * A lookup per possible index in the hash list NVS keeps in RAM. */
static unsigned stored_fabrics(void) {
  nvs_handle_t handle;
  unsigned count = 0;
  esp_err_t opened = nvs_open_from_partition(storage_map_nvs_label(STORAGE_MATTER_KVS), "CHIP_KVS",
                                             NVS_READONLY, &handle);
  if (opened == ESP_ERR_NVS_NOT_FOUND)
    return 0; /* no namespace yet: the stack has never started on this store */
  if (opened != ESP_OK)
    return MATTER_STORE_MAX_FABRICS;
  for (unsigned index = 1; index <= 254; ++index) { /* kMinValidFabricIndex..kMaxValidFabricIndex */
    char key[16];
    nvs_type_t type;
    snprintf(key, sizeof(key), "f/%x/m", index);
    if (nvs_find_key(handle, key, &type) == ESP_OK)
      ++count;
  }
  nvs_close(handle);
  return count < MATTER_STORE_MAX_FABRICS ? count : MATTER_STORE_MAX_FABRICS;
}

matter_storage_start_t matter_storage_prepare_start(void) {
  matter_store_state_t state;
  size_t available;
  /* The rule reserves for the fabrics that exist; the stack reports them once it has started,
   * and what it stores before that is weighed with this count. */
  matter_storage_set_fabrics(stored_fabrics());
  if (!matter_storage_read(&state, &available))
    return MATTER_STORAGE_UNREADABLE;
  if (available >= matter_store_reserve(&state))
    return MATTER_STORAGE_HEALTHY;
  if (available >= matter_store_floor(&state) + MATTER_STORE_INTERNAL_ENTRIES)
    return MATTER_STORAGE_BELOW_RESERVE;
  nvs_handle_t handle;
  if (nvs_open_from_partition(storage_map_nvs_label(STORAGE_MATTER_KVS), "CHIP_KVS", NVS_READWRITE,
                              &handle) != ESP_OK)
    return MATTER_STORAGE_BELOW_RESERVE;
  for (unsigned index = 0; index < MATTER_STORE_MAX_SUBSCRIPTIONS; ++index) {
    char key[16];
    snprintf(key, sizeof(key), "g/su/%x", index);
    (void)nvs_erase_key(handle, key); /* absent ones answer NOT_FOUND */
  }
  (void)nvs_commit(handle);
  nvs_close(handle);
  return MATTER_STORAGE_SHED;
}
