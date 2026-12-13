#include "wifi_broker_nvs.h"
#include "storage_map.h"
#include <nvs.h>

namespace wifi_broker {
namespace {
constexpr const char *kNamespace = "wifi_broker";
constexpr const char *kKey = "state";
struct Handle {
  nvs_handle_t value = 0;
  bool opened = false;
  ~Handle() {
    if (opened)
      nvs_close(value);
  }
  esp_err_t Open(nvs_open_mode_t mode) {
    esp_err_t result = nvs_open_from_partition(storage_map_nvs_label(STORAGE_WIFI_JOURNAL),
                                               kNamespace, mode, &value);
    opened = result == ESP_OK;
    return result;
  }
};
} // namespace

Result NvsStorage::Read(Blob &blob) {
  blob.fill(0);
  Handle h;
  esp_err_t error = h.Open(NVS_READONLY);
  if (error == ESP_ERR_NVS_NOT_FOUND)
    return Result::Missing;
  if (error != ESP_OK)
    return Result::StorageError;
  size_t size = 0;
  error = nvs_get_blob(h.value, kKey, nullptr, &size);
  if (error == ESP_ERR_NVS_NOT_FOUND)
    return Result::Missing;
  if (error == ESP_ERR_NVS_TYPE_MISMATCH || (error == ESP_OK && size != blob.size()))
    return Result::Corrupt;
  if (error != ESP_OK)
    return Result::StorageError;
  error = nvs_get_blob(h.value, kKey, blob.data(), &size);
  if (error != ESP_OK || size != blob.size()) {
    Wipe(blob.data(), blob.size());
    return Result::StorageError;
  }
  return Result::Ok; // Schema/CRC validation belongs to Broker::Open.
}

Result NvsStorage::Write(const Blob &blob) {
  Record checked;
  bool valid = Decode(blob, checked);
  Wipe(&checked, sizeof(checked));
  if (!valid)
    return Result::Invalid;
  nvs_stats_t stats{};
  if (nvs_get_stats(storage_map_nvs_label(STORAGE_WIFI_JOURNAL), &stats) != ESP_OK ||
      stats.available_entries < kRequiredAvailableEntries)
    return Result::StorageError;
  {
    Handle h;
    if (h.Open(NVS_READWRITE) != ESP_OK ||
        nvs_set_blob(h.value, kKey, blob.data(), blob.size()) != ESP_OK ||
        nvs_commit(h.value) != ESP_OK)
      return Result::StorageError;
  }
  // Reopen and verify. Never erase the record after an uncertain result.
  Blob readback{};
  Result result = Read(readback);
  bool equal = result == Result::Ok && readback == blob;
  Wipe(readback.data(), readback.size());
  return equal ? Result::Ok : Result::StorageError;
}
} // namespace wifi_broker
