#include "xiaomi_rpc.h"
#include "../components/xiaomi/onboarding_rpc.h"
#include "boot_health.h"
#include "decimal64.h"
#include "favorite_speed.h"
#include "miot_product.h"
#include "wifi_broker_platform.h"
#include "xiaomi_policy.h"
#include "xiaomi_services.h"
#ifndef MIOT_HOST_TEST
#include "diag_journal.h"
#include "sdkconfig.h"
#endif
// MCU images exist only for a product whose MCU runs this project's firmware.
#if defined(CONFIG_MCU_MIIO_EXT) || defined(MIOT_HOST_TEST)
#define MCU_IMAGES 1
#include "mcu_auto.h"
#include "stm32_update.h"
#endif
#ifdef MIOT_HOST_TEST
#include "tests/support/miio_platform.h"
extern "C" {
#include "mcu_link.h"
}
#else
#include "matter_features.h"
extern "C" {
#include "mcu_link.h"
}
#include <esp_app_desc.h>
#include <esp_heap_caps.h>
#include <esp_mac.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <platform/CHIPDeviceLayer.h>
#endif
#include <atomic>
#include <cJSON.h>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {
using xiaomi_rpc::error;
using xiaomi_rpc::field;
using xiaomi_rpc::integer;
using xiaomi_rpc::one_string;
using xiaomi_rpc::result;
constexpr size_t MaxProperties = 15; // Standard mb3 status batch; split into UART batches.
constexpr int64_t kResultWaitUs = 5000LL * 1000LL;
constexpr unsigned kResultSpins = 250; // 250 delays of 20 ms, in case the clock does not move.
uint32_t seconds() { return (uint32_t)(esp_timer_get_time() / 1000000); }
bool wait_result(uint32_t ticket, miot_tracked_result_t *out) {
  int64_t start = esp_timer_get_time();
  for (unsigned spin = 0; spin < kResultSpins; ++spin) {
    if (mcu_link_take_result(ticket, out))
      return true;
    if (esp_timer_get_time() - start >= kResultWaitUs)
      break;
    vTaskDelay(pdMS_TO_TICKS(20));
  }
  mcu_link_abandon_result(ticket);
  return false;
}
struct Admission {
  miot_property_t properties[MIOT_BATCH_MAX];
  size_t count;
  miot_operation_t op;
  uint32_t ticket;
  std::atomic<bool> ready{true};
} admission;
void admit(intptr_t) {
  // All control sources share manual-priority semantics on the CHIP task.
  admission.ticket = mcu_link_request_tracked(admission.op, admission.properties, admission.count);
  // A write of the AQI update duration 13:9 alone is a client's status poll, not a control.
  auto &first = admission.properties[0];
  bool poll = admission.op == MIOT_GET || (admission.op == MIOT_SET && admission.count == 1 &&
                                           first.siid == 13 && first.piid == 9);
  if (admission.ticket && !poll)
    matter_features_manual();
  admission.ready.store(true);
}
// Hands what `admission` holds to the control task and waits for the MCU's matched answer.
// Returns why nothing was sent, or nullptr; `complete` then says whether the statuses arrived.
const char *transact(miot_tracked_result_t &completed, bool &complete) {
  admission.ticket = 0;
  admission.ready.store(false);
  if (chip::DeviceLayer::PlatformMgr().ScheduleWork(admit, 0) != CHIP_NO_ERROR) {
    admission.ready.store(true);
    return "Control task unavailable";
  }
  while (!admission.ready.load())
    vTaskDelay(pdMS_TO_TICKS(20));
  if (!admission.ticket)
    return "UART busy or awaiting recovery";
  bool got = wait_result(admission.ticket, &completed);
  complete = got && (completed.outcome == MIOT_DONE || completed.outcome == MIOT_REJECTED);
  return nullptr;
}
cJSON *properties(uint64_t did, const char *method, const cJSON *params) {
  int count = cJSON_GetArraySize(params);
  bool write = !strcmp(method, "set_properties");
  if (!cJSON_IsArray(params) || count < 1 || count > (int)MaxProperties || !admission.ready.load())
    return error(-32602, "Invalid property batch");
  struct Property {
    uint16_t siid, piid;
    const char *did;
    const cJSON *value;
    int32_t code;
  } requested[MaxProperties]{};
  char default_did[DECIMAL64_SIZE];
  decimal_u64(default_did, sizeof(default_did), did);
  for (int i = 0; i < count; ++i) {
    const auto *item = cJSON_GetArrayItem(params, i);
    uint32_t siid, piid;
    const cJSON *did = field(item, "did");
    if (!cJSON_IsObject(item) || !integer(field(item, "siid"), UINT16_MAX, siid) || !siid ||
        !integer(field(item, "piid"), UINT16_MAX, piid) || !piid ||
        (did && (!cJSON_IsString(did) || strlen(did->valuestring) > 32)))
      return error(-32602, "Invalid property address/correlation");
    const char *label = did ? did->valuestring : default_did;
    for (const char *c = label; *c; ++c)
      if ((unsigned char)*c < 32 || (unsigned char)*c > 126)
        return error(-32602, "Correlation must be printable ASCII");
    for (int j = 0; j < i; ++j)
      if (requested[j].siid == siid && requested[j].piid == piid)
        return error(-32602, "Duplicate property");
    requested[i] = {(uint16_t)siid, (uint16_t)piid, label, field(item, "value"), -4004};
  }
  auto *values = cJSON_CreateArray();
  if (!values)
    return nullptr;
  for (int offset = 0; offset < count;) {
    int indices[MIOT_BATCH_MAX];
    admission.count = 0;
    admission.op = write ? MIOT_SET : MIOT_GET;
    while (offset < count && admission.count < MIOT_BATCH_MAX) {
      auto &p = requested[offset];
      auto &out = admission.properties[admission.count];
      out = {};
      out.siid = p.siid;
      out.piid = p.piid;
      // Each item gets the code the stock module would give it (docs/MIIO_LAN.md,
      // "Properties"): a value the line cannot carry is refused as a bad value, and what the
      // MCU link does not carry gets the controller's code without a UART transaction.
      if (write &&
          (!p.value ||
           (!cJSON_IsBool(p.value) && !cJSON_IsNumber(p.value) && !cJSON_IsString(p.value)) ||
           !cJSON_PrintPreallocated((cJSON *)p.value, out.value, sizeof(out.value), false)))
        p.code = -4005;
      else {
        // A free favorite speed goes to the MCU as the nearest of its 15 (main/favorite_speed.h).
        if (!PURIFIER_COMPANION && write)
          favorite_write_snap(out.siid, out.piid, out.value, sizeof(out.value));
        if (int32_t refused = mcu_link_refusal(admission.op, &out))
          p.code = refused;
        else
          indices[admission.count++] = offset;
      }
      ++offset;
    }
    if (!admission.count)
      continue;
    miot_tracked_result_t completed{};
    bool complete = false;
    if (const char *unsent = transact(completed, complete)) {
      cJSON_Delete(values);
      return error(-32000, unsent);
    }
    for (size_t i = 0; i < admission.count; ++i)
      requested[indices[i]].code = complete ? completed.status[i] : -4004;
    if (!complete)
      break;
  }
  for (int i = 0; i < count; ++i) {
    auto &p = requested[i];
    cJSON *item = cJSON_CreateObject();
    if (!item) {
      cJSON_Delete(values);
      return nullptr;
    }
    cJSON_AddStringToObject(item, "did", p.did);
    cJSON_AddNumberToObject(item, "siid", p.siid);
    cJSON_AddNumberToObject(item, "piid", p.piid);
    if (!write && p.code == 0) {
      miot_mb3_value_t value;
      if (!mcu_link_get(p.siid, p.piid, &value))
        p.code = -4004;
      else {
        cJSON *scalar = cJSON_Parse(value.lexical);
        if (!scalar) {
          cJSON_Delete(item);
          cJSON_Delete(values);
          return nullptr;
        }
        cJSON_AddItemToObject(item, "value", scalar);
      }
    }
    cJSON_AddNumberToObject(item, "code", p.code);
    cJSON_AddItemToArray(values, item);
  }
  return result(values);
}
// An action without arguments (docs/MIIO_LAN.md, "Actions"): one UART transaction, answered
// with the status the MCU gave it. Which actions are admitted is the MCU link's table.
cJSON *action(uint64_t did, const cJSON *params) {
  uint32_t siid, aiid;
  const cJSON *label = field(params, "did"), *in = field(params, "in");
  if (!cJSON_IsObject(params) || !integer(field(params, "siid"), UINT16_MAX, siid) ||
      !integer(field(params, "aiid"), UINT16_MAX, aiid) ||
      (label && (!cJSON_IsString(label) || strlen(label->valuestring) > 32)) ||
      (in && (!cJSON_IsArray(in) || in->child)) || !admission.ready.load())
    return error(-32602, "Invalid action or arguments");
  for (const char *c = label ? label->valuestring : ""; *c; ++c)
    if ((unsigned char)*c < 32 || (unsigned char)*c > 126)
      return error(-32602, "Correlation must be printable ASCII");
  admission.properties[0] = {};
  admission.properties[0].siid = (uint16_t)siid;
  admission.properties[0].piid = (uint16_t)aiid;
  admission.count = 1;
  admission.op = MIOT_ACTION;
  // An action the MCU link does not carry gets the controller's code, like any other.
  int32_t code = mcu_link_refusal(MIOT_ACTION, admission.properties);
  miot_tracked_result_t completed{};
  bool complete = false;
  if (!code) {
    if (const char *unsent = transact(completed, complete))
      return error(-32000, unsent);
    code = complete ? completed.status[0] : -4004;
  }
  char default_did[DECIMAL64_SIZE];
  decimal_u64(default_did, sizeof(default_did), did);
  cJSON *reply = cJSON_CreateObject();
  if (reply) {
    cJSON_AddStringToObject(reply, "did", label ? label->valuestring : default_did);
    cJSON_AddNumberToObject(reply, "siid", siid);
    cJSON_AddNumberToObject(reply, "aiid", aiid);
    cJSON_AddNumberToObject(reply, "code", code);
    cJSON_AddItemToObject(reply, "out", cJSON_CreateArray());
  }
  return result(reply);
}
// The owner's two maintenance requests end in a restart: the reboot action of the MCU link
// (docs/LIFECYCLE_RECOVERY.md), admitted only with idle UART and no other lifecycle action, which
// restarts the unit from the main loop this long after the answer was sent.
constexpr unsigned kRestartSeconds = 4;
// A restart now would cut an update short.
bool updating() {
  const char *state = xiaomi_ota_state();
  if (strcmp(state, "idle") && strcmp(state, "failed"))
    return true;
#ifdef MCU_IMAGES
  const char *mcu = stm32_update_state();
  if (mcu && strcmp(mcu, "failed"))
    return true;
#endif
  return false;
}
cJSON *restarting(cJSON *reply) {
  if (reply)
    cJSON_AddNumberToObject(reply, "restart", kRestartSeconds);
  return result(reply);
}
// matter.reset_onboarding (docs/MIIO_LAN.md, docs/FACTORY_DATA.md): the record is marked for
// replacement, the window closed, and the next start draws the new values in its entropy bracket.
cJSON *reset_onboarding(const matter_onboarding_t &current, const cJSON *params) {
  const cJSON *code = field(params, "confirm"), *keep = field(params, "keep_fabrics");
  if (!cJSON_IsObject(params) || !cJSON_IsString(code) || (keep && !cJSON_IsBool(keep)))
    return error(-32602, "Require confirm (the current manual code); keep_fabrics is a boolean");
  if (strcmp(code->valuestring, current.manual))
    return error(-32602, "confirm is not the current manual pairing code");
  if (current.fabrics && !cJSON_IsTrue(keep))
    return error(-32602, "Commissioned: keep_fabrics true is required; fabrics are kept");
  if (boot_health_pending())
    return error(-32000, "The image is on trial; nothing was changed");
  if (updating())
    return error(-32000, "An update is running; nothing was changed");
  if (!mcu_link_schedule_lifecycle(MIOT_LIFE_REBOOT))
    return error(-32000, "No restart can be admitted now; nothing was changed");
  if (!matter_factory_renew())
    return error(-32000, "The record could not be marked; the unit restarts unchanged");
  cJSON *reply = cJSON_CreateObject();
  if (reply)
    cJSON_AddNumberToObject(reply, "fabrics", current.fabrics);
  return restarting(reply);
}
// The Xiaomi account this unit logs in to the Cloud for (docs/XIAOMI_CLOUD.md, "Binding over the
// LAN"). The holder of the LAN token names it. Wi-Fi, token and fabrics stay. The restart that
// follows applies it. The account number goes into no answer and no log.
cJSON *set_account(const cJSON *params) {
  const cJSON *uid = field(params, "uid"), *region = field(params, "region"),
              *offset = field(params, "gmt_offset");
  uint64_t account = 0;
  bool digits = cJSON_IsString(uid) && uid->valuestring[0] && strlen(uid->valuestring) < 20;
  for (const char *c = digits ? uid->valuestring : ""; *c; ++c) {
    digits = digits && *c >= '0' && *c <= '9';
    account = account * 10 + (uint64_t)(*c - '0');
  }
  if (!digits || !account)
    return error(-32602, "uid is the account number as a string of digits");
  if (!cJSON_IsString(region) || strlen(region->valuestring) != 2)
    return error(-32602, "region is two characters");
  if (offset && (!cJSON_IsNumber(offset) || offset->valuedouble != offset->valueint ||
                 offset->valueint < -14 * 3600 || offset->valueint > 14 * 3600))
    return error(-32602, "gmt_offset is in seconds, at most 14 hours");
  if (updating())
    return error(-32000, "An update is running; nothing was changed");
  switch (wifi_broker_set_account(account, region->valuestring, offset ? offset->valueint : 0)) {
  case WIFI_BROKER_ACCOUNT_SET:
    break;
  case WIFI_BROKER_ACCOUNT_REGION:
    return error(-32602, "This image does not serve that region");
  default:
    return error(-32000, "Busy; nothing was changed");
  }
  // Without the restart it takes effect at the next one.
  (void)mcu_link_schedule_lifecycle(MIOT_LIFE_REBOOT);
  return one_string("ok");
}
// boot.select_other (docs/BOOT_HEALTH.md): the other application slot, at the next start.
cJSON *select_other(const cJSON *params) {
  const cJSON *image = field(params, "image");
  bool stock = cJSON_IsString(image) && !strcmp(image->valuestring, "stock");
  if (!stock && (!cJSON_IsString(image) || strcmp(image->valuestring, "previous")))
    return error(-32602, "image is stock or previous");
  if (updating())
    return error(-32000, "An update is running; nothing was changed");
  char version[33];
  switch (boot_health_other(version)) {
  case BOOT_HEALTH_OTHER_TRIAL:
    return error(-32000, "The image is on trial or kept; nothing was changed");
  case BOOT_HEALTH_OTHER_NONE:
    return error(-32000, "The other slot holds no bootable image; nothing was changed");
  case BOOT_HEALTH_OTHER_STOCK:
    if (!stock)
      return error(-32602, "The other slot holds an image of another project");
    break;
  case BOOT_HEALTH_OTHER_UNKNOWN:
    // Another project's image that is not the one recorded at the first start: only on the
    // caller's explicit word.
    if (!stock)
      return error(-32602, "The other slot holds an image of another project");
    if (!cJSON_IsTrue(field(params, "force")))
      return error(-32602, "The other slot holds an image of another project that was not recorded "
                           "as the stock firmware; force true selects it");
    break;
  case BOOT_HEALTH_OTHER_PREVIOUS:
    if (stock)
      return error(-32602, "The other slot holds an image of this project");
    break;
  }
  if (!mcu_link_schedule_lifecycle(MIOT_LIFE_REBOOT))
    return error(-32000, "No restart can be admitted now; nothing was changed");
  if (!boot_health_select_other(stock))
    return error(-32000, "The other slot could not be selected; the unit restarts unchanged");
  cJSON *reply = cJSON_CreateObject();
  if (reply) {
    cJSON_AddStringToObject(reply, "image", stock ? "stock" : "previous");
    cJSON_AddStringToObject(reply, "version", version);
  }
  return restarting(reply);
}
std::atomic_flag rpc_busy = ATOMIC_FLAG_INIT;
} // namespace
// What the stock firmware adds to miIO.info and _otc.info about the link, the MCU and the memory,
// in its format. The access point is its signal alone: no ssid, bssid or netif is reported.
bool xiaomi_info_link_fields(cJSON *object) {
  wifi_ap_record_t ap;
  char mcu[5];
  if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
    cJSON *link = cJSON_AddObjectToObject(object, "ap");
    if (!link || !cJSON_AddNumberToObject(link, "rssi", ap.rssi))
      return false;
  }
  if (mcu_link_mcu_version(mcu) && !cJSON_AddStringToObject(object, "mcu_fw_ver", mcu))
    return false;
  return cJSON_AddNumberToObject(object, "mmfree", heap_caps_get_free_size(MALLOC_CAP_8BIT)) &&
         cJSON_AddNumberToObject(object, "ipflag", 1) &&
         cJSON_AddStringToObject(object, "miio_ver", "0.0.8");
}
namespace {
cJSON *dispatch(uint64_t did, const char *method, const cJSON *params, const char *lan_peer) {
  if (rpc_busy.test_and_set())
    return error(-32000, "Another control request is active");
  struct Release {
    ~Release() { rpc_busy.clear(); }
  } release;
  if (!strcmp(method, "get_properties") || !strcmp(method, "set_properties"))
    return properties(did, method, params);
  if (!strcmp(method, "action"))
    return action(did, params);
  if (!strcmp(method, "miIO.info")) {
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    char text[18];
    snprintf(text, sizeof(text), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3],
             mac[4], mac[5]);
    auto *info = cJSON_CreateObject();
    if (!info)
      return nullptr;
    cJSON_AddStringToObject(info, "model", MIOT_PRODUCT_MODEL);
    cJSON_AddStringToObject(info, "fw_ver", esp_app_get_description()->version);
    cJSON_AddStringToObject(info, "hw_ver", "esp32");
    cJSON_AddStringToObject(info, "mac", text);
    cJSON_AddNumberToObject(info, "life", seconds());
    cJSON_AddStringToObject(info, "boot", boot_health_report());
    if (!xiaomi_info_link_fields(info)) {
      cJSON_Delete(info);
      return nullptr;
    }
    return result(info);
  }
  // The same methods on every purifier: on some the way into the bootloader is not known.
  if (!PURIFIER_MCU_UPDATE && lan_peer &&
      (!strcmp(method, "mcu.install") || !strcmp(method, "mcu.get_update") ||
       (!strcmp(method, "miIO.ota") && field(params, "mcu_url"))))
    return error(-32000, "MCU updates are not supported on this model");
#ifdef MCU_IMAGES
  // MCU images (docs/MIIO_LAN.md): an authenticated LAN caller only, as the application's own.
  if (!strcmp(method, "miIO.ota") && field(params, "mcu_url")) {
    const cJSON *url = field(params, "mcu_url"), *sha = field(params, "file_sha256"),
                *name = field(params, "mcu_kind");
    stm32_update_kind_t kind = STM32_UPDATE_APP;
    uint32_t install;
    if (cJSON_IsString(name) && !strcmp(name->valuestring, "stock"))
      kind = STM32_UPDATE_STOCK;
    else if (cJSON_IsString(name) && !strcmp(name->valuestring, "eeprom"))
      kind = STM32_UPDATE_EEPROM;
    else if (name && (!cJSON_IsString(name) || strcmp(name->valuestring, "app")))
      return error(-32602, "mcu_kind is app, stock or eeprom");
    if (field(params, "app_url") || !cJSON_IsString(url) || !cJSON_IsString(sha) ||
        !integer(field(params, "install"), 1, install) || (install && kind == STM32_UPDATE_EEPROM))
      return error(-32602, "Require mcu_url alone, file_sha256 and install");
    if (!xiaomi_lan_ota_target(url->valuestring, lan_peer))
      return error(-32602, "OTA requires an authenticated LAN caller hosting its own image");
    if (install)
      mcu_auto_keep();
    return stm32_update_start(url->valuestring, sha->valuestring, kind, install != 0,
                              cJSON_IsTrue(field(params, "replace")),
                              cJSON_IsTrue(field(params, "without_backup")))
               ? one_string("ok")
               : error(-32000, "OTA busy or URL/metadata invalid");
  }
  if (lan_peer && !strcmp(method, "mcu.install")) {
    const cJSON *name = field(params, "image");
    bool stock = cJSON_IsString(name) && !strcmp(name->valuestring, "stock");
    if (!stock && (!cJSON_IsString(name) || strcmp(name->valuestring, "app")))
      return error(-32602, "image is app or stock");
    mcu_auto_keep();
    return stm32_update_start(nullptr, nullptr, stock ? STM32_UPDATE_STOCK : STM32_UPDATE_APP, true,
                              false, cJSON_IsTrue(field(params, "without_backup")))
               ? one_string("ok")
               : error(-32000, "Update busy");
  }
  if (lan_peer && !strcmp(method, "mcu.get_update")) {
    const char *state = stm32_update_state();
    auto *report = cJSON_CreateObject();
    if (!report)
      return nullptr;
    cJSON_AddStringToObject(report, "state", state ? state : "idle");
    cJSON_AddNumberToObject(report, "progress", stm32_update_progress());
    cJSON_AddNumberToObject(report, "result", stm32_update_last_result());
    // What the MCU started after the last install's transfer: the end of the transfer alone
    // says nothing of what runs (docs/MIIO_LAN.md, "MCU images").
    cJSON_AddNumberToObject(report, "boot", stm32_update_boot());
    // What is stored and verifies now; not while a job is writing or reading the store.
    if (!state || !strcmp(state, "failed")) {
      static const char *const names[] = {"app", "stock", "eeprom"};
      for (int kind = STM32_UPDATE_APP; kind <= STM32_UPDATE_EEPROM; ++kind) {
        uint32_t length = 0;
        if (!stm32_update_store_verify((stm32_update_kind_t)kind, &length, nullptr))
          length = 0;
        cJSON_AddNumberToObject(report, names[kind - 1], length);
      }
    }
    return result(report);
  }
#endif
  const bool backup = lan_peer && !strcmp(method, "miIO.xdumper");
  if (backup || !strcmp(method, "miIO.ota")) {
    // A trial image still owns its rollback slot.
    if (boot_health_pending())
      return error(-32000, "The image is on trial or kept; nothing was changed");
    if (backup && (field(params, "mcu_url") || field(params, "restore_stock")))
      return error(-32602, "XDUMPER is ESP maintenance only");
    const cJSON *url = field(params, "app_url"), *md5 = field(params, "file_md5");
    uint32_t install;
    if (!cJSON_IsObject(params) || !cJSON_IsString(url) || !cJSON_IsString(md5) ||
        !integer(field(params, "install"), 1, install) || install != 1)
      return error(-32602, "Require app_url, file_md5 and install=1");
    if (!xiaomi_lan_ota_target(url->valuestring, lan_peer))
      return error(-32602, "OTA requires an authenticated LAN caller hosting its own image");
    // The authenticated owner request may write the inactive slot, including
    // when it contains the manufacturer's firmware. The OTA backend verifies
    // the image before selecting it for boot.
    const cJSON *same = field(params, "same_version");
    if (same && (backup || !cJSON_IsBool(same)))
      return error(-32602, "same_version is true or false, for the application only");
    return (backup ? xiaomi_xdumper_start(url->valuestring, md5->valuestring)
                   : xiaomi_ota_start(url->valuestring, md5->valuestring, cJSON_IsTrue(same)))
               ? one_string("ok")
               : error(-32000, "OTA busy or URL/metadata invalid");
  }
  // One update at a time: while an MCU image is on its way the two queries answer for it, in
  // the words they use for the application's own update. An MCU job that failed is reported
  // until an update of either kind is under way again.
  const char *ota_state = xiaomi_ota_state();
  unsigned ota_progress = xiaomi_ota_progress();
#ifdef MCU_IMAGES
  const char *mcu_state = stm32_update_state();
  if (mcu_state && (strcmp(mcu_state, "failed") || !strcmp(ota_state, "idle"))) {
    ota_state = mcu_state;
    ota_progress = stm32_update_progress();
  }
#endif
  if (!strcmp(method, "miIO.get_ota_state"))
    return one_string(ota_state);
  if (!strcmp(method, "miIO.get_ota_progress")) {
    auto *a = cJSON_CreateArray();
    if (a)
      cJSON_AddItemToArray(a, cJSON_CreateNumber(ota_progress));
    return result(a);
  }
  if (xiaomi_rpc::is_binding_notice(method))
    return one_string("ok");
  // A restart, from either side; the Cloud's unbind is a restart that forgets the account first.
  bool unbind = !strcmp(method, "miIO.restore");
  if (unbind || !strcmp(method, "miIO.reboot")) {
    if (unbind && lan_peer)
      return error(-30020, "service not available");
    if (updating() || !mcu_link_schedule_lifecycle(MIOT_LIFE_REBOOT))
      return error(-30012, "busy");
    if (unbind && !wifi_broker_forget_account())
      return error(-30012, "busy; the unit restarts bound");
    return one_string("ok");
  }
  if (lan_peer && !strcmp(method, "cloud.set_account"))
    return set_account(params);
  // Back to the other application slot (docs/BOOT_HEALTH.md): an authenticated LAN caller only.
  if (lan_peer && !strcmp(method, "boot.select_other"))
    return select_other(params);
#ifndef MIOT_HOST_TEST
  // The journal kept across software restarts (docs/DIAG_JOURNAL.md), for an authenticated LAN
  // caller: {"part":"events"}, or {"part":"log","offset":n} for the warning lines from `n`.
  if (lan_peer && !strcmp(method, "diag.get")) {
    const cJSON *part =
        cJSON_IsObject(params) ? cJSON_GetObjectItemCaseSensitive(params, "part") : nullptr;
    const diag_journal_t *journal = diag_journal();
    cJSON *payload = cJSON_CreateObject();
    if (!payload)
      return error(-32000, "No memory");
    cJSON_AddNumberToObject(payload, "boots", journal->boots);
    if (!cJSON_IsString(part) || !strcmp(part->valuestring, "events")) {
      static diag_event_t events[DIAG_EVENTS];
      size_t n = diag_journal_copy_events(journal, events, DIAG_EVENTS);
      cJSON *list = cJSON_AddArrayToObject(payload, "events");
      for (size_t i = 0; list && i < n; ++i) {
        const double row[] = {(double)events[i].boot, (double)events[i].ms, (double)events[i].code,
                              (double)events[i].arg};
        cJSON_AddItemToArray(list, cJSON_CreateDoubleArray(row, 4));
      }
    } else if (!strcmp(part->valuestring, "log")) {
      const cJSON *at = cJSON_GetObjectItemCaseSensitive(params, "offset");
      uint32_t offset = 0;
      if (at && !integer(at, DIAG_LOG_BYTES, offset)) {
        cJSON_Delete(payload);
        return error(-32602, "offset: 0 to 2048");
      }
      static char chunk[801];
      size_t n = diag_journal_copy_log(journal, offset, chunk, sizeof(chunk));
      cJSON_AddStringToObject(payload, "log", chunk);
      cJSON_AddNumberToObject(payload, "used", journal->log_used);
      cJSON_AddNumberToObject(payload, "next", offset + n);
    } else {
      cJSON_Delete(payload);
      return error(-32602, "part: events or log");
    }
    return result(payload);
  }
#endif
  auto renew = !strcmp(method, "matter.reset_onboarding") ? reset_onboarding : nullptr;
  return xiaomi_rpc::onboarding(method, params, lan_peer, renew);
}
} // namespace
extern "C" bool xiaomi_rpc_request_id(const char *input, uint32_t *id) {
  return xiaomi_rpc::request_id(input, id);
}
extern "C" bool xiaomi_rpc_request_reads_only(const char *input) {
  uint32_t id;
  auto *request = xiaomi_rpc::parse_request(input, id);
  bool reads = false;
  if (request) {
    const char *method = field(request, "method")->valuestring;
    static const char *const kReads[] = {"miIO.info", "get_properties", "miIO.get_ota_state",
                                         "miIO.get_ota_progress"};
    for (const char *name : kReads)
      reads = reads || !strcmp(method, name);
  }
  cJSON_Delete(request);
  return reads;
}
extern "C" bool xiaomi_rpc_dispatch(uint64_t did, const char *input, char *output, size_t capacity,
                                    const char *lan_peer) {
  return xiaomi_rpc::handle(did, input, output, capacity, lan_peer, dispatch);
}

#ifdef MIOT_HOST_TEST
extern "C" bool miio_test_dispatch(const char *input, char *output, size_t capacity) {
  return xiaomi_rpc_dispatch(UINT64_C(0x12345678aabbccdd), input, output, capacity, "192.168.1.10");
}
// As the Cloud session calls the dispatcher: without a LAN peer.
extern "C" bool miio_test_dispatch_cloud(const char *input, char *output, size_t capacity) {
  return xiaomi_rpc_dispatch(UINT64_C(0x12345678aabbccdd), input, output, capacity, nullptr);
}
#endif
