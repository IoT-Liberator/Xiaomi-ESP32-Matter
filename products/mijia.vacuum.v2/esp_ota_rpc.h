#pragma once
#include "../../components/xiaomi/onboarding_rpc.h"
#include "boot_health.h"
#include "rvc_ota.h"
#include "xiaomi_services.h"

namespace rvc_rpc {
inline cJSON *ota_reply(cJSON *scalar) {
  auto *array = cJSON_CreateArray();
  if (!array || !scalar || !cJSON_AddItemToArray(array, scalar)) {
    cJSON_Delete(array);
    cJSON_Delete(scalar);
    return nullptr;
  }
  return xiaomi_rpc::result(array);
}

// Only the authenticated LAN caller can serve a signed ESP32 application.
// The shared update backend owns the image check and the write lease.
inline cJSON *start_ota(const cJSON *params, const char *peer, bool backup = false) {
  using namespace xiaomi_rpc;
  const auto *url = field(params, "app_url"), *md5 = field(params, "file_md5");
  const auto *replace = field(params, "replace_stock");
  const auto *restore = field(params, "restore_stock");
  const auto *same = field(params, "same_version");
  uint32_t install;
  if (!peer || !cJSON_IsObject(params) || !cJSON_IsString(url) || !cJSON_IsString(md5) ||
      !integer(field(params, "install"), 1, install) || install != 1 ||
      (replace && !cJSON_IsBool(replace)) || (same && (backup || restore || !cJSON_IsBool(same))) ||
      (restore && (backup || !cJSON_IsTrue(restore) || replace)))
    return error(-32602, "Require app_url, file_md5 and install=1");
  for (const auto *arg = params->child; arg; arg = arg->next)
    if (strcmp(arg->string, "app_url") && strcmp(arg->string, "file_md5") &&
        strcmp(arg->string, "install") && strcmp(arg->string, "replace_stock") &&
        strcmp(arg->string, "restore_stock") && strcmp(arg->string, "same_version"))
      return error(-32602, "ESP application only");
  if (strlen(md5->valuestring) != 32 || strspn(md5->valuestring, "0123456789abcdefABCDEF") != 32 ||
      !xiaomi_lan_ota_target(url->valuestring, peer))
    return error(-32602, "Invalid checksum or LAN source");
  if (rvc_ota_busy())
    return error(-32000, "OTA busy");
  char version[33];
  const auto other = boot_health_other(version);
  // A detached board can be kept for lack of Amicro. Allow explicit owner
  // recovery there, without claiming the trial passed or enabling automatic OTA.
  if (other == BOOT_HEALTH_OTHER_TRIAL &&
      !(restore && boot_health_kept() && !strcmp(boot_health_report(), "kept-local")))
    return error(-32000, "Trial or kept image");
  // An authenticated owner OTA request may replace the inactive Stock slot.
  // `replace_stock` remains accepted for clients of earlier firmware.
  bool accepted = restore ? rvc_restore_stock(url->valuestring, md5->valuestring)
                  : backup
                      ? xiaomi_xdumper_start(url->valuestring, md5->valuestring)
                      : xiaomi_ota_start(url->valuestring, md5->valuestring, cJSON_IsTrue(same));
  return accepted ? ota_reply(cJSON_CreateString("ok")) : error(-32000, "OTA unavailable");
}
} // namespace rvc_rpc
