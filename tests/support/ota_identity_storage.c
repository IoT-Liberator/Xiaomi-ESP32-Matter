#include "ota_identity_storage.h"
#include "nvs.h"
#include <assert.h>
#include <string.h>
esp_app_desc_t test_running, test_candidate;
const esp_partition_t test_partition = {2};
int test_open_error, test_set_error, test_commit_error, test_get_error, test_desc_error;
size_t test_record_size;
unsigned test_closes, test_sets, test_commits;
bool test_record_present;
ota_identity_t test_stored;
static ota_identity_t staged;
void test_storage_reset(void) {
  test_running = (esp_app_desc_t){.magic_word = ESP_APP_DESC_MAGIC_WORD,
                                .project_name = "airpurifier_3h_matter", .version = "0.7.0"};
  test_candidate = test_running;
  strcpy(test_candidate.version, "0.7.1");
  test_open_error = test_set_error = test_commit_error = test_get_error = test_desc_error = 0;
  test_closes = test_sets = test_commits = 0;
  test_record_size = sizeof(test_stored);
  test_record_present = false;
  memset(&test_stored, 0, sizeof(test_stored));
}
const esp_app_desc_t *esp_app_get_description(void) { return &test_running; }
esp_err_t esp_ota_get_partition_description(const esp_partition_t *p, esp_app_desc_t *out) {
  assert(p == &test_partition);
  *out = test_candidate;
  return test_desc_error;
}
esp_err_t nvs_open(const char *name, int mode, nvs_handle_t *handle) {
  assert(!strcmp(name, "ota_identity"));
  assert(mode == NVS_READWRITE || mode == NVS_READONLY);
  *handle = 7;
  return test_open_error;
}
esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *data, size_t size) {
  assert(handle == 7 && !strcmp(key, "candidate") && size == sizeof(staged));
  ++test_sets;
  if (!test_set_error) memcpy(&staged, data, size);
  return test_set_error;
}
esp_err_t nvs_commit(nvs_handle_t handle) {
  assert(handle == 7);
  ++test_commits;
  if (!test_commit_error) { test_stored = staged; test_record_present = true; }
  return test_commit_error;
}
esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *data, size_t *size) {
  assert(handle == 7 && !strcmp(key, "candidate"));
  size_t copy = *size < test_record_size ? *size : test_record_size;
  memcpy(data, &test_stored, copy);
  *size = test_record_size;
  return test_get_error || !test_record_present ? -1 : ESP_OK;
}
void nvs_close(nvs_handle_t handle) { assert(handle == 7); ++test_closes; }
