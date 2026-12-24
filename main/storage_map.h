#pragma once
/* Where every kind of persistent data lives on the manufacturer's partition table
 * (partitions-stock.csv), which stays on the unit and is never rewritten. storage_map.c is
 * the implementation; no other source names a partition. docs/STORAGE_MAP.md. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  STORAGE_SYSTEM,            /* ESP-IDF default NVS: Wi-Fi, PHY, the application's own namespaces */
  STORAGE_WIFI_JOURNAL,      /* Wi-Fi broker journal (namespace wifi_broker) */
  STORAGE_FACTORY,           /* Matter factory-data provider (namespace chip-factory) */
  STORAGE_XIAOMI,            /* Xiaomi enrollment record (namespace xiaomi) */
  STORAGE_MATTER_CONFIG,     /* connectedhomeip namespace chip-config */
  STORAGE_MATTER_COUNTERS,   /* connectedhomeip namespace chip-counters */
  STORAGE_MATTER_KVS,        /* connectedhomeip key-value store (namespace CHIP_KVS) */
  STORAGE_MATTER_ATTRIBUTES, /* esp-matter non-volatile attributes (esp_matter_kvs, node) */
  STORAGE_MCU_IMAGES,        /* MCU image store (stm32_update_store.h): raw partition */
  STORAGE_STOCK_RECORDS,     /* manufacturer's records: read-only, never an NVS write target */
  STORAGE_ROLE_COUNT
} storage_role_t;

typedef enum {
  STORAGE_ABSENT,    /* not a role: there is no partition */
  STORAGE_NVS,       /* used through the NVS API under the partition label */
  STORAGE_RAW,       /* used through the partition API; writable by its owner */
  STORAGE_READ_ONLY, /* never written and never erased by any code path */
} storage_access_t;

typedef struct {
  const char *label; /* partition label, NULL when absent */
  uint8_t type;      /* partition type as in the table */
  uint8_t subtype;   /* partition subtype as in the table */
  storage_access_t access;
} storage_place_t;

/* Never NULL for a valid role; the entry has access STORAGE_ABSENT when there is no partition. */
const storage_place_t *storage_map_place(storage_role_t role);

/* Label to pass to the NVS API, or NULL when the role is not NVS storage. */
const char *storage_map_nvs_label(storage_role_t role);

/* Both return an esp_err_t value. The first makes STORAGE_SYSTEM usable and replaces
 * nvs_flash_init(); the second makes every partition of the Matter roles, of STORAGE_FACTORY, of
 * STORAGE_XIAOMI and of STORAGE_WIFI_JOURNAL usable and must return ESP_OK before the Matter
 * stack is created or any of those roles is opened. Neither erases a partition of the table. The
 * second registers the unallocated range that holds the device records and erases that range
 * once, before its first use, when it holds anything but erased flash (docs/STORAGE_MAP.md). */
int storage_map_init_system(void);
int storage_map_init_matter(void);

/* The partition of STORAGE_MCU_IMAGES as raw flash, for the MCU image store alone
 * (main/stm32_update_store.c). Offsets count from the start of the partition. Each call returns
 * an esp_err_t value, refuses a range that is not inside the partition, and fails on a unit whose
 * table does not have the partition where the stock table has it. Erases take whole sectors. */
#define STORAGE_MCU_IMAGES_BYTES 0x100000u
#define STORAGE_SECTOR_BYTES 0x1000u
int storage_map_mcu_images_read(uint32_t offset, void *data, size_t size);
int storage_map_mcu_images_write(uint32_t offset, const void *data, size_t size);
int storage_map_mcu_images_erase(uint32_t offset, size_t size);

/* `minvs` read, for the migration of the stock firmware's settings (main/stock_records.h). Same
 * rules as above: an esp_err_t value, a range inside the partition, the partition where the stock
 * table has it. */
#define STORAGE_STOCK_RECORDS_BYTES 0x4000u
int storage_map_stock_records_read(uint32_t offset, void *data, size_t size);
/* The only write to `minvs`: clears one bit, the one that makes the record at `offset` live.
 * Refused unless a live record starts there. */
int storage_map_stock_record_retire(uint32_t offset);

#ifdef __cplusplus
}
#endif
