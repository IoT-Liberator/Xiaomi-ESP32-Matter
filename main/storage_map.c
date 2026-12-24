/* The manufacturer's partition table (partitions-stock.csv), which this firmware never rewrites.
 * `nvs` keeps the ESP-IDF system data alone. The Wi-Fi broker journal, the per-device factory
 * record and the Xiaomi enrollment record live in the flash the table leaves unallocated between
 * `coredump` and `minvs`: that range has no table entry, so it is registered at start-up as an
 * external partition and then used as NVS. Matter's own storage goes to `coredump`, which it
 * has to itself and which the table does not mark as NVS: it is found by type and subtype and
 * handed to NVS by pointer, after which the SDK finds it by label. `mimcu` holds the MCU image
 * store, which reaches it as raw flash through the three calls at the end of this file. `minvs`
 * is read by the last call, once, for the migration of the stock settings, and never written.
 * docs/STORAGE_MAP.md has the reasons. */
#include "storage_map.h"
#include "esp_partition.h"
#include "nvs_flash.h"
#include <string.h>
#ifndef STORAGE_MAP_HOST_TEST
#include "esp_log.h"
#include <inttypes.h>
#endif

#define TYPE_DATA 0x01
#define SUBTYPE_NVS 0x02
#define SUBTYPE_COREDUMP 0x03
#define SUBTYPE_MIMCU 0xFD
#define SUBTYPE_MINVS 0xFE

/* The stock table around the unallocated range (tools/storage_layout.py checks these figures
 * against partitions-stock.csv, and the range below against the gap it computes from it). */
#define SECTOR_BYTES 0x1000
#define COREDUMP_OFFSET 0x3E3000
#define COREDUMP_BYTES 0x10000
#define MINVS_OFFSET 0x3F8000
#define MINVS_BYTES 0x4000
#define MIMCU_OFFSET 0x2E3000
#define MIMCU_BYTES 0x100000
/* Device records: everything from the end of `coredump` to the start of `minvs`. */
#define DEVICE_OFFSET (COREDUMP_OFFSET + COREDUMP_BYTES)
#define DEVICE_BYTES (MINVS_OFFSET - DEVICE_OFFSET)

_Static_assert(DEVICE_OFFSET == 0x3F3000 && DEVICE_BYTES == 0x5000, "device record range");
_Static_assert(DEVICE_OFFSET + DEVICE_BYTES == MINVS_OFFSET, "the range ends where minvs starts");
_Static_assert(MINVS_BYTES == STORAGE_STOCK_RECORDS_BYTES, "stock records size");
_Static_assert(DEVICE_OFFSET % SECTOR_BYTES == 0 && DEVICE_BYTES % SECTOR_BYTES == 0, "sectors");
_Static_assert(MIMCU_BYTES == STORAGE_MCU_IMAGES_BYTES && SECTOR_BYTES == STORAGE_SECTOR_BYTES &&
                   MIMCU_OFFSET + MIMCU_BYTES == COREDUMP_OFFSET,
               "MCU image partition");
/* NVS needs a page to collect into and at least two to store in. */
_Static_assert(DEVICE_BYTES / SECTOR_BYTES >= 3, "too few NVS pages");

/* First word of an NVS page that the library has initialised (nvs_flash: active, full, being
 * freed). An erased page reads 0xFFFFFFFF. */
#define NVS_PAGE_ACTIVE 0xFFFFFFFEu
#define NVS_PAGE_FULL 0xFFFFFFFCu
#define NVS_PAGE_FREEING 0xFFFFFFF8u

static const storage_place_t absent = {NULL, 0, 0, STORAGE_ABSENT};
static const storage_place_t nvs = {"nvs", TYPE_DATA, SUBTYPE_NVS, STORAGE_NVS};
static const storage_place_t device = {"devrec", TYPE_DATA, SUBTYPE_NVS, STORAGE_NVS};
static const storage_place_t matter = {"coredump", TYPE_DATA, SUBTYPE_COREDUMP, STORAGE_NVS};
static const storage_place_t mcu_images = {"mimcu", TYPE_DATA, SUBTYPE_MIMCU, STORAGE_RAW};
static const storage_place_t stock_records = {"minvs", TYPE_DATA, SUBTYPE_MINVS, STORAGE_READ_ONLY};

/* Set by esp_partition_register_external() alone; lives until restart. */
static const esp_partition_t *device_partition;

const storage_place_t *storage_map_place(storage_role_t role) {
  switch (role) {
  case STORAGE_SYSTEM:
    return &nvs;
  case STORAGE_WIFI_JOURNAL:
  case STORAGE_FACTORY:
  case STORAGE_XIAOMI:
    return &device;
  case STORAGE_MATTER_CONFIG:
  case STORAGE_MATTER_COUNTERS:
  case STORAGE_MATTER_KVS:
  case STORAGE_MATTER_ATTRIBUTES:
    return &matter;
  case STORAGE_MCU_IMAGES:
    return &mcu_images;
  case STORAGE_STOCK_RECORDS:
    return &stock_records;
  default:
    return &absent;
  }
}

const char *storage_map_nvs_label(storage_role_t role) {
  const storage_place_t *place = storage_map_place(role);
  return place->access == STORAGE_NVS ? place->label : NULL;
}

int storage_map_init_system(void) { return nvs_flash_init(); }

/* The range has no owner in the stock table and may hold anything on a unit that never ran this
 * firmware. Once NVS has initialised a page there, the range is NVS's and is never erased here
 * again, whatever else it holds: a damaged page is the library's to recover. Before that, content
 * that is not erased flash is removed in one deliberate step, so that NVS starts on empty flash
 * instead of meeting foreign pages one at a time. An interrupted erase is repeated at the next
 * start: the range still has no NVS page. */
static esp_err_t prepare_first_use(void) {
  uint8_t block[128];
  for (uint32_t page = 0; page < DEVICE_BYTES; page += SECTOR_BYTES) {
    uint32_t state;
    esp_err_t error = esp_partition_read(device_partition, page, &state, sizeof(state));
    if (error != ESP_OK)
      return error;
    if (state == NVS_PAGE_ACTIVE || state == NVS_PAGE_FULL || state == NVS_PAGE_FREEING)
      return ESP_OK;
  }
  uint8_t first[16];
  uint32_t crc = 0xFFFFFFFFu;
  bool foreign = false;
  for (uint32_t offset = 0; offset < DEVICE_BYTES; offset += sizeof(block)) {
    esp_err_t error = esp_partition_read(device_partition, offset, block, sizeof(block));
    if (error != ESP_OK)
      return error;
    if (!offset)
      memcpy(first, block, sizeof(first));
    for (size_t i = 0; i < sizeof(block); ++i) {
      foreign |= block[i] != 0xFF;
      crc ^= block[i];
      for (int bit = 0; bit < 8; ++bit)
        crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
  }
  if (!foreign)
    return ESP_OK;
  /* What is about to go, so that a unit's log tells what the range held (docs/STORAGE_MAP.md). */
  crc = ~crc;
#ifdef STORAGE_MAP_HOST_TEST
  storage_map_test_foreign(first, crc);
#else
  ESP_LOGW("storage_map",
           "Erasing the device-record range, which is not NVS: first bytes %02x%02x%02x%02x "
           "%02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x, CRC-32 %08" PRIx32,
           first[0], first[1], first[2], first[3], first[4], first[5], first[6], first[7], first[8],
           first[9], first[10], first[11], first[12], first[13], first[14], first[15], crc);
#endif
  return esp_partition_erase_range(device_partition, 0, DEVICE_BYTES);
}

static esp_err_t init_device_records(const esp_partition_t *below) {
  /* Only on the table this map describes: `coredump` must end where the range starts. The
   * registration itself refuses a range that overlaps any entry of the table on the unit, so it
   * cannot reach into `minvs` even on a table that differs. */
  if (below->address != COREDUMP_OFFSET || below->size != COREDUMP_BYTES)
    return ESP_ERR_NOT_SUPPORTED;
  esp_err_t error = ESP_OK;
  if (!device_partition)
    error = esp_partition_register_external(
        NULL, DEVICE_OFFSET, DEVICE_BYTES, device.label, (esp_partition_type_t)device.type,
        (esp_partition_subtype_t)device.subtype, &device_partition);
  if (error != ESP_OK)
    return error;
  error = prepare_first_use();
  if (error != ESP_OK)
    return error;
  return nvs_flash_init_partition_ptr(device_partition);
}

int storage_map_init_matter(void) {
  const esp_partition_t *partition = esp_partition_find_first(
      (esp_partition_type_t)matter.type, (esp_partition_subtype_t)matter.subtype, matter.label);
  if (!partition)
    return ESP_ERR_NOT_FOUND;
  esp_err_t error = init_device_records(partition);
  if (error != ESP_OK)
    return error;
  return nvs_flash_init_partition_ptr(partition);
}

/* The MCU image store's flash. The partition is used only where the stock table has it: on any
 * other table nothing is read, written or erased. Returns NULL with the reason in *error. */
static const esp_partition_t *mcu_images_at(uint32_t offset, size_t size, esp_err_t *error) {
  const esp_partition_t *mcu_partition =
      esp_partition_find_first((esp_partition_type_t)mcu_images.type,
                               (esp_partition_subtype_t)mcu_images.subtype, mcu_images.label);
  if (!mcu_partition)
    *error = ESP_ERR_NOT_FOUND;
  else if (mcu_partition->address != MIMCU_OFFSET || mcu_partition->size != MIMCU_BYTES)
    *error = ESP_ERR_NOT_SUPPORTED;
  else if (offset > MIMCU_BYTES || size > MIMCU_BYTES - offset)
    *error = ESP_ERR_INVALID_SIZE;
  else
    return mcu_partition;
  return NULL;
}

int storage_map_mcu_images_read(uint32_t offset, void *data, size_t size) {
  esp_err_t error;
  const esp_partition_t *mcu_partition = mcu_images_at(offset, size, &error);
  return mcu_partition ? esp_partition_read(mcu_partition, offset, data, size) : error;
}

int storage_map_mcu_images_write(uint32_t offset, const void *data, size_t size) {
  esp_err_t error;
  const esp_partition_t *mcu_partition = mcu_images_at(offset, size, &error);
  return mcu_partition ? esp_partition_write(mcu_partition, offset, data, size) : error;
}

int storage_map_mcu_images_erase(uint32_t offset, size_t size) {
  esp_err_t error;
  const esp_partition_t *mcu_partition = mcu_images_at(offset, size, &error);
  if (offset % SECTOR_BYTES || size % SECTOR_BYTES)
    return ESP_ERR_INVALID_SIZE;
  return mcu_partition ? esp_partition_erase_range(mcu_partition, offset, size) : error;
}

/* `minvs`: through its own table entry, where the stock table has it. */
static const esp_partition_t *stock_records_at(uint32_t offset, size_t size, esp_err_t *error) {
  const storage_place_t *place = storage_map_place(STORAGE_STOCK_RECORDS);
  const esp_partition_t *found = esp_partition_find_first(
      (esp_partition_type_t)place->type, (esp_partition_subtype_t)place->subtype, place->label);
  *error = !found                                                         ? ESP_ERR_NOT_FOUND
           : found->address != MINVS_OFFSET || found->size != MINVS_BYTES ? ESP_ERR_NOT_SUPPORTED
           : offset > MINVS_BYTES || size > MINVS_BYTES - offset          ? ESP_ERR_INVALID_SIZE
                                                                          : ESP_OK;
  return *error == ESP_OK ? found : NULL;
}
int storage_map_stock_records_read(uint32_t offset, void *data, size_t size) {
  esp_err_t error;
  const esp_partition_t *stock_partition = stock_records_at(offset, size, &error);
  return stock_partition ? esp_partition_read(stock_partition, offset, data, size) : error;
}
int storage_map_stock_record_retire(uint32_t offset) {
  static const uint8_t live[3] = {0x55, 0xAA, 0xFF}, retired = 0xFF & ~1;
  uint8_t head[3];
  esp_err_t error;
  const esp_partition_t *stock_partition = stock_records_at(offset, sizeof(head), &error);
  if (!stock_partition)
    return error;
  if ((error = esp_partition_read(stock_partition, offset, head, sizeof(head))) != ESP_OK)
    return error;
  if (memcmp(head, live, sizeof(head)))
    return ESP_ERR_INVALID_STATE;
  if ((error = esp_partition_write(stock_partition, offset + 2, &retired, 1)) != ESP_OK ||
      (error = esp_partition_read(stock_partition, offset, head, sizeof(head))) != ESP_OK)
    return error;
  return head[2] == retired ? ESP_OK : ESP_FAIL;
}
