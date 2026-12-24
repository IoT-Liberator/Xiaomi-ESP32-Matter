#pragma once
/* A small typed key-value store with the NVS calls the factory record uses, for the host:
 * values are replaced whole, as NVS replaces them, and a test can cut the power before any
 * write. Not a flash emulator. */
#include "esp_partition.h"
#include <stdbool.h>

#ifndef ESP_FAIL
#define ESP_FAIL (-1)
#endif
#define ESP_ERR_NVS_NOT_FOUND 0x1102
#define ESP_ERR_NVS_TYPE_MISMATCH 0x1103
#define ESP_ERR_NVS_NOT_ENOUGH_SPACE 0x1105
#define ESP_ERR_NVS_INVALID_LENGTH 0x110c

typedef uint32_t nvs_handle_t;
typedef enum { NVS_READONLY, NVS_READWRITE } nvs_open_mode_t;
typedef enum { FAKE_NVS_U32 = 1, FAKE_NVS_STR, FAKE_NVS_BLOB } fake_nvs_type_t;

esp_err_t nvs_open_from_partition(const char *label, const char *name, nvs_open_mode_t mode,
                                  nvs_handle_t *handle);
void nvs_close(nvs_handle_t handle);
esp_err_t nvs_get_u32(nvs_handle_t handle, const char *key, uint32_t *value);
esp_err_t nvs_set_u32(nvs_handle_t handle, const char *key, uint32_t value);
esp_err_t nvs_get_str(nvs_handle_t handle, const char *key, char *value, size_t *size);
esp_err_t nvs_set_str(nvs_handle_t handle, const char *key, const char *value);
esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *value, size_t *size);
esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *value, size_t size);
esp_err_t nvs_erase_key(nvs_handle_t handle, const char *key);
esp_err_t nvs_erase_all(nvs_handle_t handle);
esp_err_t nvs_commit(nvs_handle_t handle);

/* Test controls. */
typedef struct {
  char label[17], name[16], key[16];
  fake_nvs_type_t type;
  size_t size;
  uint8_t data[256];
} fake_nvs_entry_t;

void fake_nvs_reset(void);
/* The power fails before the write numbered `after` from now (0: the next one); every later call
 * fails until fake_nvs_power_on(). A negative count never cuts. */
void fake_nvs_cut_after(int after);
void fake_nvs_power_on(void);
bool fake_nvs_dead(void);
unsigned fake_nvs_writes(void); /* set and erase calls that changed the store since the reset */
void fake_nvs_fail_reads(bool fail);
/* Every later set fails with this error, before any change, until it is set back to ESP_OK. */
void fake_nvs_fail_writes(esp_err_t err);
/* A write that reports success and stores one flipped bit: what a read-back must catch. */
void fake_nvs_corrupt_write(int index);
const fake_nvs_entry_t *fake_nvs_find(const char *label, const char *name, const char *key);
size_t fake_nvs_count(const char *label, const char *name);
const fake_nvs_entry_t *fake_nvs_at(size_t index); /* NULL past the end */
