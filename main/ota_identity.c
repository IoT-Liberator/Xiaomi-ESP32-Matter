#include "ota_identity.h"
#include "purifier_wire.h"
#include "xiaomi_policy.h"
#include <string.h>
bool ota_identity_matches(const ota_identity_t *id, const char project[32],
                          const char version[32]) {
  uint32_t number;
  return id && memchr(id->project, 0, sizeof(id->project)) &&
         memchr(id->version, 0, sizeof(id->version)) && memchr(project, 0, 32) &&
         memchr(version, 0, 32) && id->project[0] && !strcmp(id->project, project) &&
         !strcmp(id->version, version) && xiaomi_version_number(version, &number) &&
         number == id->target && id->target >= id->previous;
}
#include <esp_app_desc.h>
#include <esp_ota_ops.h>
#include <nvs.h>
#if __has_include("sdkconfig.h")
#include "sdkconfig.h"
#endif
#if CONFIG_MCU_MIIO_EXT
#include "matter_autocurve.h"
#endif
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
#define UNIFIED(project) false
#else
#define UNIFIED(project) (!strncmp(project, "airpurifier_matter", 32))
#endif
const char *ota_identity_project(const char incoming[32]) {
  return UNIFIED(incoming) ? incoming : esp_app_get_description()->project_name;
}
bool ota_identity_prepare(const esp_partition_t *partition, uint32_t target, uint32_t current) {
  esp_app_desc_t candidate;
  const esp_app_desc_t *running = esp_app_get_description();
  uint32_t running_version;
  if (!partition || esp_ota_get_partition_description(partition, &candidate) != ESP_OK ||
      candidate.magic_word != ESP_APP_DESC_MAGIC_WORD ||
      !xiaomi_version_number(running->version, &running_version) || running_version != current)
    return false;
  ota_identity_t id = {.previous = current, .target = target};
  memcpy(id.project, ota_identity_project(candidate.project_name), sizeof(id.project));
  memcpy(id.version, candidate.version, sizeof(id.version));
  if (!ota_identity_matches(&id, candidate.project_name, candidate.version))
    return false;
  nvs_handle_t handle;
  if (nvs_open("ota_identity", NVS_READWRITE, &handle) != ESP_OK)
    return false;
  bool ok =
      nvs_set_blob(handle, "candidate", &id, sizeof(id)) == ESP_OK && nvs_commit(handle) == ESP_OK;
  nvs_close(handle);
#if CONFIG_MCU_MIIO_EXT
  /* The target's first boot skips the StartUpOnOff policies (docs/AUTO_CURVE.md). */
  if (ok)
    autocurve_ota_target(id.version);
#endif
  return ok;
}
bool ota_identity_candidate_valid(void) {
  nvs_handle_t handle;
  if (nvs_open("ota_identity", NVS_READONLY, &handle) != ESP_OK)
    return false;
  ota_identity_t id;
  size_t size = sizeof(id);
  bool ok = nvs_get_blob(handle, "candidate", &id, &size) == ESP_OK && size == sizeof(id);
  nvs_close(handle);
  const esp_app_desc_t *running = esp_app_get_description();
  return ok && ota_identity_matches(&id, running->project_name, running->version);
}
