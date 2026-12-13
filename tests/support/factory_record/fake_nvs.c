#include "nvs.h"
#include <string.h>

#define ENTRIES 64
#define HANDLES 8

static fake_nvs_entry_t entries[ENTRIES];
static size_t entry_count;
static struct {
  bool open, writable;
  char label[17], name[16];
} handles[HANDLES];
static int cut_after = -1, corrupt_at = -1;
static bool dead, fail_reads;
static esp_err_t fail_writes;
static unsigned writes;

void fake_nvs_reset(void) {
  memset(entries, 0, sizeof(entries));
  memset(handles, 0, sizeof(handles));
  entry_count = 0;
  cut_after = corrupt_at = -1;
  dead = fail_reads = false;
  fail_writes = ESP_OK;
  writes = 0;
}
void fake_nvs_cut_after(int after) { cut_after = after; }
void fake_nvs_power_on(void) {
  dead = false;
  cut_after = -1;
  memset(handles, 0, sizeof(handles));
}
bool fake_nvs_dead(void) { return dead; }
unsigned fake_nvs_writes(void) { return writes; }
void fake_nvs_fail_reads(bool fail) { fail_reads = fail; }
void fake_nvs_fail_writes(esp_err_t err) { fail_writes = err; }
void fake_nvs_corrupt_write(int index) { corrupt_at = index; }

static fake_nvs_entry_t *find(const char *label, const char *name, const char *key) {
  for (size_t i = 0; i < entry_count; ++i)
    if (!strcmp(entries[i].label, label) && !strcmp(entries[i].name, name) &&
        !strcmp(entries[i].key, key))
      return &entries[i];
  return NULL;
}
const fake_nvs_entry_t *fake_nvs_find(const char *label, const char *name, const char *key) {
  return find(label, name, key);
}
size_t fake_nvs_count(const char *label, const char *name) {
  size_t count = 0;
  for (size_t i = 0; i < entry_count; ++i)
    count += !strcmp(entries[i].label, label) && !strcmp(entries[i].name, name);
  return count;
}
const fake_nvs_entry_t *fake_nvs_at(size_t index) {
  return index < entry_count ? &entries[index] : NULL;
}

esp_err_t nvs_open_from_partition(const char *label, const char *name, nvs_open_mode_t mode,
                                  nvs_handle_t *handle) {
  if (dead || !label || !name || strlen(label) > 16 || strlen(name) > 15)
    return ESP_FAIL;
  /* A namespace exists once it holds a value; reading one that does not is NOT_FOUND. */
  if (mode == NVS_READONLY && fake_nvs_count(label, name) == 0)
    return ESP_ERR_NVS_NOT_FOUND;
  for (unsigned i = 0; i < HANDLES; ++i)
    if (!handles[i].open) {
      handles[i].open = true;
      handles[i].writable = mode == NVS_READWRITE;
      strcpy(handles[i].label, label);
      strcpy(handles[i].name, name);
      *handle = i + 1;
      return ESP_OK;
    }
  return ESP_FAIL;
}
void nvs_close(nvs_handle_t handle) {
  if (handle >= 1 && handle <= HANDLES)
    handles[handle - 1].open = false;
}

static bool usable(nvs_handle_t handle, const char *key) {
  return !dead && handle >= 1 && handle <= HANDLES && handles[handle - 1].open && key &&
         strlen(key) <= 15;
}

/* True when the power fails before this write. */
static bool cut(void) {
  if (cut_after == 0) {
    dead = true;
    cut_after = -1;
    return true;
  }
  if (cut_after > 0)
    --cut_after;
  return false;
}

static esp_err_t get(nvs_handle_t handle, const char *key, fake_nvs_type_t type, void *value,
                     size_t *size) {
  if (!usable(handle, key) || fail_reads)
    return ESP_FAIL;
  fake_nvs_entry_t *entry = find(handles[handle - 1].label, handles[handle - 1].name, key);
  if (!entry)
    return ESP_ERR_NVS_NOT_FOUND;
  if (entry->type != type)
    return ESP_ERR_NVS_TYPE_MISMATCH;
  if (!value) {
    *size = entry->size;
    return ESP_OK;
  }
  if (*size < entry->size)
    return ESP_ERR_NVS_INVALID_LENGTH;
  memcpy(value, entry->data, entry->size);
  *size = entry->size;
  return ESP_OK;
}

static esp_err_t set(nvs_handle_t handle, const char *key, fake_nvs_type_t type, const void *value,
                     size_t size) {
  if (!usable(handle, key) || !handles[handle - 1].writable || size > sizeof(entries[0].data))
    return ESP_FAIL;
  fake_nvs_entry_t *entry = find(handles[handle - 1].label, handles[handle - 1].name, key);
  if (entry && entry->type != type)
    return ESP_ERR_NVS_TYPE_MISMATCH;
  if (!entry && entry_count == ENTRIES)
    return ESP_FAIL;
  if (fail_writes != ESP_OK)
    return fail_writes;
  if (cut())
    return ESP_FAIL;
  if (!entry) {
    entry = &entries[entry_count++];
    strcpy(entry->label, handles[handle - 1].label);
    strcpy(entry->name, handles[handle - 1].name);
    strcpy(entry->key, key);
    entry->type = type;
  }
  memset(entry->data, 0, sizeof(entry->data));
  memcpy(entry->data, value, size);
  entry->size = size;
  if (corrupt_at == 0 && size)
    entry->data[size / 2] ^= 0x10;
  if (corrupt_at >= 0)
    --corrupt_at;
  ++writes;
  return ESP_OK;
}

esp_err_t nvs_get_u32(nvs_handle_t handle, const char *key, uint32_t *value) {
  size_t size = sizeof(*value);
  return get(handle, key, FAKE_NVS_U32, value, &size);
}
esp_err_t nvs_set_u32(nvs_handle_t handle, const char *key, uint32_t value) {
  return set(handle, key, FAKE_NVS_U32, &value, sizeof(value));
}
esp_err_t nvs_get_str(nvs_handle_t handle, const char *key, char *value, size_t *size) {
  return get(handle, key, FAKE_NVS_STR, value, size);
}
esp_err_t nvs_set_str(nvs_handle_t handle, const char *key, const char *value) {
  return set(handle, key, FAKE_NVS_STR, value, strlen(value) + 1);
}
esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *value, size_t *size) {
  return get(handle, key, FAKE_NVS_BLOB, value, size);
}
esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *value, size_t size) {
  return set(handle, key, FAKE_NVS_BLOB, value, size);
}

static void drop(fake_nvs_entry_t *entry) {
  *entry = entries[--entry_count];
  memset(&entries[entry_count], 0, sizeof(entries[0]));
  ++writes;
}
esp_err_t nvs_erase_key(nvs_handle_t handle, const char *key) {
  if (!usable(handle, key) || !handles[handle - 1].writable)
    return ESP_FAIL;
  fake_nvs_entry_t *entry = find(handles[handle - 1].label, handles[handle - 1].name, key);
  if (!entry)
    return ESP_ERR_NVS_NOT_FOUND;
  if (cut())
    return ESP_FAIL;
  drop(entry);
  return ESP_OK;
}
esp_err_t nvs_erase_all(nvs_handle_t handle) {
  if (!usable(handle, "") || !handles[handle - 1].writable)
    return ESP_FAIL;
  for (size_t i = entry_count; i-- > 0;)
    if (!strcmp(entries[i].label, handles[handle - 1].label) &&
        !strcmp(entries[i].name, handles[handle - 1].name)) {
      if (cut())
        return ESP_FAIL;
      drop(&entries[i]);
    }
  return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t handle) { return usable(handle, "") ? ESP_OK : ESP_FAIL; }
