/* The one place every write to Matter's NVS partition passes through.
 *
 * connectedhomeip (three namespaces) and esp-matter store through the C interface of ESP-IDF's
 * nvs_flash, as does every other component of the image for its own partitions. The linker
 * redirects that interface here (--wrap, main/CMakeLists.txt): the functions that store a value,
 * and those that open and close a handle, so that a handle can be told from the partition and
 * namespace it was opened on. Nothing in the SDK is changed for it, and no writer can go around
 * it short of using nvs_flash's C++ handle classes, which nothing in the image does.
 *
 * A write to another partition goes straight through. A write to Matter's partition is weighed
 * by the rule of main/matter_store_rule.h against the statistics NVS keeps in RAM. One that the
 * rule refuses returns ESP_ERR_NVS_NOT_ENOUGH_SPACE, the error NVS itself gives when it is full,
 * without NVS having been touched: every caller already handles that error, and here it comes
 * while the reserve is still intact. docs/STORAGE_MAP.md, "The Matter store never runs out of
 * space". */
#include "matter_store_gate.h"
#include "matter_storage_guard.h"
#include "storage_map.h"
#include <nvs.h>
#include <stdint.h>
#include <string.h>

#ifdef MATTER_STORE_GATE_HOST
/* Host tests are single-threaded. */
#define GATE_LOCK_READY() true
#define GATE_LOCK() ((void)0)
#define GATE_UNLOCK() ((void)0)
#else
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
/* Serialises the weighing of a write with the write itself, and guards the table of handles.
 * A mutex, so a low-priority writer inherits the priority of one that waits for it. Created
 * before app_main and before any task that could store. */
static StaticSemaphore_t lock_storage;
static SemaphoreHandle_t lock;
__attribute__((constructor)) static void create_lock(void) {
  lock = xSemaphoreCreateMutexStatic(&lock_storage);
}
#define GATE_LOCK_READY() (lock != NULL)
#define GATE_LOCK() ((void)xSemaphoreTake(lock, portMAX_DELAY))
#define GATE_UNLOCK() ((void)xSemaphoreGive(lock))
#endif

/* Read-write handles open on Matter's partition, which Matter has to itself: connectedhomeip
 * and esp-matter open one per operation. */
#define MAX_OPEN_HANDLES 16
static struct {
  nvs_handle_t handle;
  uint8_t ns; /* matter_store_namespace_t */
  bool used;
} open_handles[MAX_OPEN_HANDLES];
static matter_store_gate_counters_t counters;

esp_err_t __real_nvs_open(const char *ns, nvs_open_mode_t mode, nvs_handle_t *handle);
esp_err_t __real_nvs_open_from_partition(const char *part, const char *ns, nvs_open_mode_t mode,
                                         nvs_handle_t *handle);
void __real_nvs_close(nvs_handle_t handle);

static void track(const char *part, const char *ns, nvs_open_mode_t mode, nvs_handle_t handle) {
  const char *gated = storage_map_nvs_label(STORAGE_MATTER_KVS);
  if (mode != NVS_READWRITE || !part || !ns || !gated || strcmp(part, gated) || !GATE_LOCK_READY())
    return;
  GATE_LOCK();
  int slot = -1;
  for (int i = 0; i < MAX_OPEN_HANDLES; ++i) {
    if (open_handles[i].used && open_handles[i].handle == handle) {
      slot = i; /* a handle value NVS gave out again: the close was not seen */
      break;
    }
    if (!open_handles[i].used && slot < 0)
      slot = i;
  }
  if (slot >= 0) {
    open_handles[slot].handle = handle;
    open_handles[slot].ns = (uint8_t)matter_store_namespace(ns);
    open_handles[slot].used = true;
  } else {
    ++counters.untracked; /* its writes pass unweighed: MAX_OPEN_HANDLES is too small */
  }
  GATE_UNLOCK();
}

esp_err_t __wrap_nvs_open(const char *ns, nvs_open_mode_t mode, nvs_handle_t *handle) {
  esp_err_t result = __real_nvs_open(ns, mode, handle);
  if (result == ESP_OK)
    track(NVS_DEFAULT_PART_NAME, ns, mode, *handle);
  return result;
}

esp_err_t __wrap_nvs_open_from_partition(const char *part, const char *ns, nvs_open_mode_t mode,
                                         nvs_handle_t *handle) {
  esp_err_t result = __real_nvs_open_from_partition(part, ns, mode, handle);
  if (result == ESP_OK)
    track(part, ns, mode, *handle);
  return result;
}

void __wrap_nvs_close(nvs_handle_t handle) {
  if (GATE_LOCK_READY()) {
    GATE_LOCK();
    for (int i = 0; i < MAX_OPEN_HANDLES; ++i)
      if (open_handles[i].used && open_handles[i].handle == handle)
        open_handles[i].used = false;
    GATE_UNLOCK();
  }
  __real_nvs_close(handle);
}

/* Takes the lock and returns the namespace class when the handle writes to Matter's partition;
 * returns -1, without the lock, when it does not. */
static int enter(nvs_handle_t handle) {
  if (!GATE_LOCK_READY())
    return -1;
  GATE_LOCK();
  for (int i = 0; i < MAX_OPEN_HANDLES; ++i)
    if (open_handles[i].used && open_handles[i].handle == handle)
      return open_handles[i].ns;
  GATE_UNLOCK();
  return -1;
}

/* What the value under `key` is charged now, 0 when there is none of this kind. One lookup in
 * the hash list NVS keeps in RAM and one read of a 32-byte entry. */
static unsigned stored_entries(nvs_handle_t handle, const char *key, matter_store_kind_t kind,
                               unsigned pages) {
  size_t length = 0;
  nvs_type_t type;
  switch (kind) {
  case MATTER_STORE_BLOB:
    return nvs_get_blob(handle, key, NULL, &length) == ESP_OK
               ? matter_store_cost(MATTER_STORE_BLOB, length, pages)
               : 0;
  case MATTER_STORE_STR:
    return nvs_get_str(handle, key, NULL, &length) == ESP_OK && length
               ? matter_store_cost(MATTER_STORE_STR, length - 1, pages)
               : 0;
  default:
    return nvs_find_key(handle, key, &type) == ESP_OK && type != NVS_TYPE_STR &&
                   type != NVS_TYPE_BLOB
               ? 1
               : 0;
  }
}

/* With the lock held. */
static bool admit(nvs_handle_t handle, int ns, const char *key, matter_store_kind_t kind,
                  size_t bytes) {
  matter_store_class_t class_ =
      matter_store_classify((matter_store_namespace_t)ns, key ? key : "", kind, bytes);
  matter_store_state_t state;
  size_t available;
  if (!matter_storage_read(&state, &available)) {
    /* No statistics, no evidence of room: only what cannot be refused goes on. */
    if (class_ == MATTER_STORE_MUST)
      return true;
    ++counters.refused;
    return false;
  }
  if (class_ == MATTER_STORE_MUST) {
    if (available < matter_store_placement(kind, bytes, state.pages))
      ++counters.below_floor; /* the reserve did not hold: NVS decides */
    return true;
  }
  if (matter_store_admit_write(&state, class_, kind, bytes,
                               key ? stored_entries(handle, key, kind, state.pages) : 0, available))
    return true;
  ++counters.refused;
  return false;
}

#define INTEGER_SETTER(name, type)                                                                 \
  esp_err_t __real_nvs_set_##name(nvs_handle_t handle, const char *key, type value);               \
  esp_err_t __wrap_nvs_set_##name(nvs_handle_t handle, const char *key, type value) {              \
    int ns = enter(handle);                                                                        \
    if (ns < 0)                                                                                    \
      return __real_nvs_set_##name(handle, key, value);                                            \
    esp_err_t result = admit(handle, ns, key, MATTER_STORE_INT, 0)                                 \
                           ? __real_nvs_set_##name(handle, key, value)                             \
                           : ESP_ERR_NVS_NOT_ENOUGH_SPACE;                                         \
    GATE_UNLOCK();                                                                                 \
    return result;                                                                                 \
  }
INTEGER_SETTER(i8, int8_t)
INTEGER_SETTER(u8, uint8_t)
INTEGER_SETTER(i16, int16_t)
INTEGER_SETTER(u16, uint16_t)
INTEGER_SETTER(i32, int32_t)
INTEGER_SETTER(u32, uint32_t)
INTEGER_SETTER(i64, int64_t)
INTEGER_SETTER(u64, uint64_t)

esp_err_t __real_nvs_set_str(nvs_handle_t handle, const char *key, const char *value);
esp_err_t __wrap_nvs_set_str(nvs_handle_t handle, const char *key, const char *value) {
  int ns = enter(handle);
  if (ns < 0)
    return __real_nvs_set_str(handle, key, value);
  esp_err_t result = admit(handle, ns, key, MATTER_STORE_STR, value ? strlen(value) : 0)
                         ? __real_nvs_set_str(handle, key, value)
                         : ESP_ERR_NVS_NOT_ENOUGH_SPACE;
  GATE_UNLOCK();
  return result;
}

esp_err_t __real_nvs_set_blob(nvs_handle_t handle, const char *key, const void *value,
                              size_t length);
esp_err_t __wrap_nvs_set_blob(nvs_handle_t handle, const char *key, const void *value,
                              size_t length) {
  int ns = enter(handle);
  if (ns < 0)
    return __real_nvs_set_blob(handle, key, value, length);
  esp_err_t result = admit(handle, ns, key, MATTER_STORE_BLOB, length)
                         ? __real_nvs_set_blob(handle, key, value, length)
                         : ESP_ERR_NVS_NOT_ENOUGH_SPACE;
  GATE_UNLOCK();
  return result;
}

void matter_store_gate_counters(matter_store_gate_counters_t *out) {
  if (GATE_LOCK_READY()) {
    GATE_LOCK();
    *out = counters;
    GATE_UNLOCK();
  } else {
    *out = counters;
  }
}
