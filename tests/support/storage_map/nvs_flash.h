#pragma once
/* Narrow fake of the NVS partition API for compiling the storage maps on the host. */
#include "esp_partition.h"

esp_err_t nvs_flash_init(void);
esp_err_t nvs_flash_init_partition(const char *label);
esp_err_t nvs_flash_init_partition_ptr(const esp_partition_t *partition);
