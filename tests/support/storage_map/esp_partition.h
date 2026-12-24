#pragma once
/* Narrow fake of the partition API for compiling the storage maps on the host. */
#include <stddef.h>
#include <stdint.h>

typedef int esp_err_t;
/* main/storage_map.c on the host: what the first use of the device-record range logs before it
 * erases content that is not NVS, its first 16 bytes and the CRC-32 of the whole range. */
#define STORAGE_MAP_HOST_TEST 1
void storage_map_test_foreign(const uint8_t first[16], uint32_t crc);
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_INVALID_SIZE 0x104
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_NOT_SUPPORTED 0x106

typedef int esp_partition_type_t;
typedef int esp_partition_subtype_t;
typedef struct {
  esp_partition_type_t type;
  esp_partition_subtype_t subtype;
  uint32_t address;
  uint32_t size;
  char label[17];
} esp_partition_t;

typedef struct esp_flash_t esp_flash_t;

const esp_partition_t *esp_partition_find_first(esp_partition_type_t type,
                                                esp_partition_subtype_t subtype, const char *label);
esp_err_t esp_partition_register_external(esp_flash_t *flash_chip, size_t offset, size_t size,
                                          const char *label, esp_partition_type_t type,
                                          esp_partition_subtype_t subtype,
                                          const esp_partition_t **out_partition);
esp_err_t esp_partition_read(const esp_partition_t *partition, size_t offset, void *destination,
                             size_t size);
esp_err_t esp_partition_write(const esp_partition_t *partition, size_t offset, const void *source,
                              size_t size);
esp_err_t esp_partition_erase_range(const esp_partition_t *partition, size_t offset, size_t size);
