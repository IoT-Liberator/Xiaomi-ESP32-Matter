#pragma once
#include "tests/support/boot_health_platform.h"

// The ESP-IDF verification API is a test double here. The signed A/B emulator
// test exercises the real implementation separately.
#define ESP_PARTITION_SUBTYPE_APP_OTA_MAX 0x20
#define ESP_APP_DESC_MAGIC_WORD 0xabcd5432u
#define ESP_IMAGE_VERIFY_SILENT 1
typedef struct {
  uint32_t offset, size;
} esp_partition_pos_t;
typedef struct {
  unsigned ignored;
} esp_image_metadata_t;
esp_err_t esp_image_verify(int mode, const esp_partition_pos_t *position,
                           esp_image_metadata_t *metadata);
esp_err_t esp_ota_get_partition_description(const esp_partition_t *part, esp_app_desc_t *out);
esp_err_t esp_ota_set_boot_partition(const esp_partition_t *part);
const esp_partition_t *esp_ota_get_boot_partition(void);
