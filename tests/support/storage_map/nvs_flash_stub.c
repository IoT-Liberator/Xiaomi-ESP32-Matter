/* For host tests that link a storage map only for its labels, and for those that give it a
 * `minvs` to read (stub_minvs: its 16 KiB, or NULL for a table without it). */
#include "nvs_flash.h"
#include <string.h>

const uint8_t *stub_minvs;
uint8_t *stub_minvs_writable; /* the same bytes, for a test that lets them be written */
static const esp_partition_t stub_minvs_partition = {1, 0xFE, 0x3F8000, 0x4000, "minvs"};

esp_err_t nvs_flash_init(void) { return ESP_OK; }
esp_err_t nvs_flash_init_partition(const char *label) {
  (void)label;
  return ESP_OK;
}
esp_err_t nvs_flash_init_partition_ptr(const esp_partition_t *partition) {
  (void)partition;
  return ESP_OK;
}
const esp_partition_t *esp_partition_find_first(esp_partition_type_t type,
                                                esp_partition_subtype_t subtype,
                                                const char *label) {
  if (stub_minvs && type == 1 && subtype == 0xFE && label && !strcmp(label, "minvs"))
    return &stub_minvs_partition;
  return NULL;
}
esp_err_t esp_partition_register_external(esp_flash_t *flash_chip, size_t offset, size_t size,
                                          const char *label, esp_partition_type_t type,
                                          esp_partition_subtype_t subtype,
                                          const esp_partition_t **out_partition) {
  (void)flash_chip;
  (void)offset;
  (void)size;
  (void)label;
  (void)type;
  (void)subtype;
  *out_partition = NULL;
  return ESP_ERR_NOT_FOUND;
}
esp_err_t esp_partition_read(const esp_partition_t *partition, size_t offset, void *destination,
                             size_t size) {
  if (partition != &stub_minvs_partition || !stub_minvs || offset + size > 0x4000)
    return ESP_ERR_NOT_FOUND;
  memcpy(destination, stub_minvs + offset, size);
  return ESP_OK;
}
esp_err_t esp_partition_erase_range(const esp_partition_t *partition, size_t offset, size_t size) {
  (void)partition;
  (void)offset;
  (void)size;
  return ESP_ERR_NOT_FOUND;
}
esp_err_t esp_partition_write(const esp_partition_t *partition, size_t offset, const void *source,
                              size_t size) {
  if (partition != &stub_minvs_partition || !stub_minvs_writable || offset + size > 0x4000)
    return ESP_ERR_NOT_FOUND;
  for (size_t i = 0; i < size; ++i) /* NOR flash: a write only clears bits */
    stub_minvs_writable[offset + i] &= ((const uint8_t *)source)[i];
  return ESP_OK;
}

/* main/storage_map.c's log of what it erases, for programs that do not look at it. */
__attribute__((weak)) void storage_map_test_foreign(const uint8_t first[16], uint32_t crc) {
  (void)first;
  (void)crc;
}
