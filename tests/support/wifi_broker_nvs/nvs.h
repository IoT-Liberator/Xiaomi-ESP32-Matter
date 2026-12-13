#pragma once
#include <cstddef>
#include <cstdint>

// Narrow fake ABI for compiling the production NVS adapter. Not a flash emulator.
using esp_err_t = int;
using nvs_handle_t = uint32_t;
enum nvs_open_mode_t { NVS_READONLY, NVS_READWRITE };
constexpr esp_err_t ESP_OK = 0, ESP_FAIL = -1, ESP_ERR_NVS_NOT_FOUND = 1,
                    ESP_ERR_NVS_TYPE_MISMATCH = 2, ESP_ERR_NVS_INVALID_LENGTH = 3;
struct nvs_stats_t {
  size_t used_entries, free_entries, available_entries, total_entries, namespace_count;
};
esp_err_t nvs_open_from_partition(const char *, const char *, nvs_open_mode_t, nvs_handle_t *);
void nvs_close(nvs_handle_t);
esp_err_t nvs_get_blob(nvs_handle_t, const char *, void *, size_t *);
esp_err_t nvs_set_blob(nvs_handle_t, const char *, const void *, size_t);
esp_err_t nvs_commit(nvs_handle_t);
esp_err_t nvs_get_stats(const char *, nvs_stats_t *);
