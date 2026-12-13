#pragma once
#include "../../components/xiaomi/onboarding_rpc.h"
#include "decimal64.h"
#include "rvc_values.h"
#include "xiaomi_rpc.h"
#include <cstdio>
#ifndef MIOT_HOST_TEST
#include <esp_app_desc.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#else
// The host supplies the MCU poll and advances the same UART engine without a scheduler.
extern "C" void rvc_rpc_wait_step(void);
#endif
#if CONFIG_ENABLE_OTA_REQUESTOR && !RVC_BENCH_J1
#include "boot_health.h"
#endif

namespace rvc_rpc {
using xiaomi_rpc::error;
using xiaomi_rpc::field;
using xiaomi_rpc::integer;
using xiaomi_rpc::result;
constexpr int Unavailable = -4004;
constexpr int Unsupported = -4003;
constexpr unsigned MaxProperties = 15; // Same external batch as the 3H dispatcher.

inline const char *version() {
#ifdef MIOT_HOST_TEST
  return "synthetic";
#else
  return esp_app_get_description()->version;
#endif
}

inline cJSON *info() {
  auto *object = cJSON_CreateObject();
  if (!object || !cJSON_AddStringToObject(object, "model", MIOT_PRODUCT_MODEL) ||
      !cJSON_AddStringToObject(object, "fw_ver", version()) ||
      !cJSON_AddStringToObject(object, "hw_ver", "esp32") ||
#ifndef MIOT_HOST_TEST
      !cJSON_AddNumberToObject(object, "life", double(esp_timer_get_time() / 1000000)) ||
#endif
#if CONFIG_ENABLE_OTA_REQUESTOR && !RVC_BENCH_J1
      !cJSON_AddStringToObject(object, "boot", boot_health_report()) ||
#endif
      !xiaomi_info_link_fields(object)) {
    cJSON_Delete(object);
    return nullptr;
  }
  return result(object);
}

// The UART worker alone owns the wire. A ticket in use by the Matter planner
// cannot be taken over or cancelled by a LAN or cloud transaction.
inline bool transact(miot_operation_t op, const miot_property_t *values, size_t count,
                     miot_tracked_result_t &out) {
  const uint32_t ticket = miot_uart_request_tracked(op, values, count);
  if (!ticket)
    return false;
  for (unsigned ms = 0; ms <= MIOT_RPC_MS; ms += 20) {
    if (miot_uart_take_result(ticket, &out))
      return true;
#ifdef MIOT_HOST_TEST
    rvc_rpc_wait_step();
#else
    vTaskDelay(pdMS_TO_TICKS(20));
#endif
  }
  // Withdraw a request still queued. A command in flight has an unknown outcome.
  miot_uart_cancel_tracked(ticket);
  out.outcome = MIOT_EXPIRED;
  return true;
}

inline bool answered(const miot_tracked_result_t &r) {
  return r.outcome == MIOT_DONE || r.outcome == MIOT_REJECTED;
}

struct Item {
  uint16_t siid, iid;
  const char *label;
  int32_t code;
};
inline bool parse(const cJSON *item, const char *key, const char *fallback, Item &out) {
  uint32_t siid, iid;
  const cJSON *did = field(item, "did");
  if (!cJSON_IsObject(item) || !integer(field(item, "siid"), UINT16_MAX, siid) || !siid ||
      !integer(field(item, key), UINT16_MAX, iid) || !iid ||
      (did && (!cJSON_IsString(did) || strlen(did->valuestring) > 32)))
    return false;
  const char *label = did ? did->valuestring : fallback;
  for (const char *p = label; *p; ++p)
    if ((unsigned char)*p < 32 || (unsigned char)*p > 126)
      return false;
  out = {uint16_t(siid), uint16_t(iid), label, Unavailable};
  return true;
}
inline cJSON *reply(const Item &item, const char *key) {
  auto *object = cJSON_CreateObject();
  if (!object || !cJSON_AddStringToObject(object, "did", item.label) ||
      !cJSON_AddNumberToObject(object, "siid", item.siid) ||
      !cJSON_AddNumberToObject(object, key, item.iid)) {
    cJSON_Delete(object);
    return nullptr;
  }
  return object;
}

inline cJSON *read_value(Item &p) {
  if (p.siid == 1) {
    switch (p.iid) {
    case 1:
      return cJSON_CreateString("Xiaomi");
    case 2:
      return cJSON_CreateString(MIOT_PRODUCT_MODEL);
    case 4:
      return cJSON_CreateString(version());
    default:
      break; // The Wi-Fi module has no verified robot serial number.
    }
  } else {
    miot_property_t value{};
    if (cached(p.siid, p.iid, value))
      return cJSON_CreateRaw(value.value);
  }
  p.code = Unavailable;
  return nullptr;
}

inline cJSON *properties(uint64_t did, const cJSON *params, bool write) {
  const int count = cJSON_GetArraySize(params);
  if (!cJSON_IsArray(params) || count < 1 || count > int(MaxProperties))
    return error(-32602, "Invalid property batch");
  char fallback[DECIMAL64_SIZE];
  decimal_u64(fallback, sizeof(fallback), did);
  Item items[MaxProperties]{};
  for (int i = 0; i < count; ++i) {
    if (!parse(cJSON_GetArrayItem(params, i), "piid", fallback, items[i]))
      return error(-32602, "Invalid property address");
    for (int j = 0; j < i; ++j)
      if (items[i].siid == items[j].siid && items[i].iid == items[j].iid)
        return error(-32602, "Duplicate property");
  }
  // Do not wait another full UART deadline when a scheduled poll has already
  // expired without a single get_down. The very first get_down re-enables live
  // reads, even before its first result. Cached and local values still work.
  bool uart_unavailable = false;
  if (!write) {
    miot_diagnostics_t d{};
    miot_uart_get_diagnostics(&d);
    uart_unavailable = d.expired_requests && !d.polls && !d.readback_seen && !d.peer_starting;
  }
  const auto op = write ? MIOT_SET : MIOT_GET;
  bool sent = false;
  for (int offset = 0; offset < count;) {
    miot_property_t batch[MIOT_BATCH_MAX]{};
    unsigned index[MIOT_BATCH_MAX];
    size_t n = 0;
    while (offset < count && n < MIOT_BATCH_MAX) {
      const int i = offset++;
      auto &p = items[i];
      const uint8_t access = rvc_spec_access(p.siid, p.iid);
      if (!(access & (write ? RVC_SPEC_WRITE : RVC_SPEC_READ))) {
        p.code = Unsupported;
        continue;
      }
      auto &v = batch[n];
      if (!write && ((access & RVC_SPEC_LOCAL) || cached(p.siid, p.iid, v))) {
        p.code = 0;
        continue;
      }
      v = {p.siid, p.iid, ""};
      if (write) {
        const cJSON *q = field(cJSON_GetArrayItem(params, i), "value");
        uint32_t number;
        if (cJSON_IsBool(q))
          strcpy(v.value, cJSON_IsTrue(q) ? "true" : "false");
        else if (integer(q, UINT32_MAX, number))
          snprintf(v.value, sizeof(v.value), "%u", unsigned(number));
        else {
          p.code = MIOT_VALUE_REFUSED;
          continue;
        }
      }
      if (!rvc_spec_request(op, &v)) {
        p.code = write ? MIOT_VALUE_REFUSED : Unsupported;
        continue;
      }
      if (!uart_unavailable)
        index[n++] = i;
    }
    if (!n)
      continue;
    miot_tracked_result_t completed{};
    if (!transact(op, batch, n, completed)) {
      if (!sent)
        return error(-32000, "UART busy");
      uart_unavailable = true;
      continue;
    }
    sent = true;
    if (!answered(completed)) {
      // Classify the rest locally without submitting a second UART request.
      // An earlier timeout must not turn a model read into a transport error.
      uart_unavailable = true;
      continue;
    }
    for (size_t j = 0; j < n; ++j)
      items[index[j]].code = completed.status[j];
  }
  auto *values = cJSON_CreateArray();
  if (!values)
    return nullptr;
  for (int i = 0; i < count; ++i) {
    auto &p = items[i];
    auto *object = reply(p, "piid");
    if (object && !write && !p.code) {
      cJSON *value = read_value(p);
      if (!p.code && (!value || !cJSON_AddItemToObject(object, "value", value))) {
        cJSON_Delete(value);
        cJSON_Delete(object);
        object = nullptr;
      }
    }
    if (!object || !cJSON_AddNumberToObject(object, "code", p.code) ||
        !cJSON_AddItemToArray(values, object)) {
      cJSON_Delete(object);
      cJSON_Delete(values);
      return nullptr;
    }
  }
  return result(values);
}

#if RVC_MIOT_CONTROL
inline cJSON *action(uint64_t did, const cJSON *params) {
  char fallback[DECIMAL64_SIZE];
  decimal_u64(fallback, sizeof(fallback), did);
  Item item{};
  const auto *args = field(params, "in");
  if (!parse(params, "aiid", fallback, item) || (args && (!cJSON_IsArray(args) || args->child)))
    return error(-32602, "Invalid action");
  miot_property_t value{item.siid, item.iid, ""};
  item.code = Unsupported;
  if (rvc_spec_request(MIOT_ACTION, &value)) {
    miot_tracked_result_t completed{};
    if (!transact(MIOT_ACTION, &value, 1, completed))
      return error(-32000, "UART busy");
    item.code = answered(completed) ? completed.status[0] : Unavailable;
  }
  auto *object = reply(item, "aiid");
  if (!object || !cJSON_AddNumberToObject(object, "code", item.code) ||
      !cJSON_AddArrayToObject(object, "out")) {
    cJSON_Delete(object);
    return nullptr;
  }
  return result(object);
}
#endif
} // namespace rvc_rpc
