// MJSTG1 uses the shared RPC envelope. Only LAN callers receive setup or diagnostic data.
// The LAN and Cloud transports own authentication and duplicate handling.
#include "../../components/xiaomi/onboarding_rpc.h"
#include "../../main/xiaomi_rpc.h"

#ifndef MIOT_HOST_TEST
#include "sdkconfig.h"
#endif
#if RVC_MIOT_RPC
#include "miot_rpc.h"

bool xiaomi_info_link_fields(cJSON *object) {
#ifndef MIOT_HOST_TEST
  wifi_ap_record_t ap{};
  if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
    auto *link = cJSON_AddObjectToObject(object, "ap");
    if (!link || !cJSON_AddNumberToObject(link, "rssi", ap.rssi))
      return false;
  }
  if (!cJSON_AddNumberToObject(object, "mmfree", heap_caps_get_free_size(MALLOC_CAP_8BIT)))
    return false;
#endif
  return cJSON_AddNumberToObject(object, "ipflag", 1) &&
         cJSON_AddStringToObject(object, "miio_ver", "0.0.8");
}
#endif
#if CONFIG_ENABLE_OTA_REQUESTOR && !RVC_BENCH_J1
#include "esp_ota_rpc.h"
#endif

#if RVC_XIAOMI_CLOUD
#include "wifi_broker_platform.h"
#endif
#if defined(MIOT_UART_STATS) || RVC_XIAOMI_CLOUD
extern "C" {
#include "miot_uart.h"
}
#endif

#ifdef MIOT_UART_STATS
#include "robot_link.h"
#include "rvc_watchdog.h"
#ifndef MIOT_HOST_TEST
#include "esp_system.h"
#endif
namespace {
// Called by the LAN task. Snapshot first, allocate the response outside the transport lock.
cJSON *uart_stats(const cJSON *params) {
  if (params && (!cJSON_IsArray(params) || params->child))
    return xiaomi_rpc::error(-32602, "Expected no parameters");
  miot_diagnostics_t d{};
  miot_uart_get_diagnostics(&d);
  rvc_miot_t state{};
  robot_link_snapshot(&state);
  const auto watchdog = rvc_watchdog_last();
#ifdef MIOT_HOST_TEST
  const unsigned reset = 0;
#else
  const unsigned reset = esp_reset_reason();
#endif
  const bool completed = d.last_siid != 0;
  const double age = d.readback_seen ? double(d.reference_ms - d.last_readback_ms) : -1;
  struct Field {
    const char *name;
    double value;
  };
  const Field fields[] = {{"rx_lines", double(d.rx_lines)},
                          {"tx_lines", double(d.tx_lines)},
                          {"polls", double(d.polls)},
                          {"reports", double(d.reports)},
                          {"events", double(d.events)},
                          {"rx_errors", double(d.rx_errors)},
                          {"fifo_overflow", double(d.fifo_overflow)},
                          {"buffer_full", double(d.buffer_full)},
                          {"parity_errors", double(d.parity_errors)},
                          {"frame_errors", double(d.frame_errors)},
                          {"breaks", double(d.breaks)},
                          {"malformed", double(d.malformed_lines)},
                          {"abandoned", double(d.abandoned_reads)},
                          {"refused", double(d.refused_values)},
                          {"readback_seen", double(d.readback_seen)},
                          {"age_ms", age},
                          {"have", double(state.have)},
                          {"queue_depth", double(d.queue_depth)},
                          {"completions", double(d.completions)},
                          {"last_op", completed ? double(d.last_op) : -1},
                          {"last_outcome", completed ? double(d.last_outcome) : -1},
                          {"siid", double(d.last_siid)},
                          {"iid", double(d.last_iid)},
                          {"reset_reason", double(reset)},
                          {"wdt_tasks", double(watchdog.tasks)},
                          {"wdt_age_ms", double(watchdog.age_ms)},
                          {"wdt_timeout_ms", double(watchdog.timeout_ms)}};
  auto *payload = cJSON_CreateObject();
  if (!payload)
    return nullptr;
  for (const auto &field : fields)
    if (!cJSON_AddNumberToObject(payload, field.name, field.value)) {
      cJSON_Delete(payload);
      return nullptr;
    }
  return xiaomi_rpc::result(payload);
}
} // namespace
#endif

extern "C" bool xiaomi_rpc_request_id(const char *input, uint32_t *id) {
  return xiaomi_rpc::request_id(input, id);
}

extern "C" bool xiaomi_rpc_request_reads_only(const char *input) {
#if RVC_MIOT_RPC
  uint32_t id;
  auto *request = xiaomi_rpc::parse_request(input, id);
  if (!request)
    return false;
  const char *method = xiaomi_rpc::field(request, "method")->valuestring;
  const bool reads = !strcmp(method, "miIO.info") || !strcmp(method, "get_properties")
#if CONFIG_ENABLE_OTA_REQUESTOR && !RVC_BENCH_J1
                     || !strcmp(method, "miIO.get_ota_state") ||
                     !strcmp(method, "miIO.get_ota_progress")
#endif
      ;
  cJSON_Delete(request);
  return reads;
#else
  (void)input;
  return false;
#endif
}

namespace {
#if RVC_XIAOMI_CLOUD
// As on 3H, the Cloud worker holds an enrollment lease through dispatch.
// Reserve the delayed ESP reboot before changing the journal. Keep the active
// session long enough to reply. This never schedules the factory-reset action.
cJSON *unlink_owner() {
#if CONFIG_ENABLE_OTA_REQUESTOR && !RVC_BENCH_J1
  const char *state = xiaomi_ota_state();
  if (rvc_ota_busy() || (strcmp(state, "idle") && strcmp(state, "failed")))
    return xiaomi_rpc::error(-30012, "busy");
#endif
  if (!miot_uart_schedule_lifecycle(MIOT_LIFE_REBOOT))
    return xiaomi_rpc::error(-30012, "busy");
  if (!wifi_broker_forget_account())
    return xiaomi_rpc::error(-30012, "busy; the unit restarts bound");
  const char *ok[] = {"ok"};
  return xiaomi_rpc::result(cJSON_CreateStringArray(ok, 1));
}
#endif

cJSON *dispatch(uint64_t did, const char *method, const cJSON *params, const char *peer) {
  (void)did;
#if RVC_XIAOMI_CLOUD
  if (!strcmp(method, "miIO.restore"))
    return peer ? xiaomi_rpc::error(-30020, "service not available") : unlink_owner();
#else
  if (!peer)
    return xiaomi_rpc::error(-32601, "Method not implemented");
#endif
#ifdef MIOT_UART_STATS
  if (peer && !strcmp(method, "rvc.get_uart_stats"))
    return uart_stats(params);
#endif
#if RVC_MIOT_RPC
  if (xiaomi_rpc::is_binding_notice(method))
    return xiaomi_rpc::one_string("ok");
  if (!strcmp(method, "miIO.info"))
    return rvc_rpc::info();
  if (!strcmp(method, "get_properties"))
    return rvc_rpc::properties(did, params, false);
#if RVC_MIOT_CONTROL
  if (!strcmp(method, "set_properties"))
    return rvc_rpc::properties(did, params, true);
  if (!strcmp(method, "action"))
    return rvc_rpc::action(did, params);
#endif
#endif
#if CONFIG_ENABLE_OTA_REQUESTOR && !RVC_BENCH_J1
  if (peer && !strcmp(method, "miIO.xdumper"))
    return rvc_rpc::start_ota(params, peer, true);
  if (peer && !strcmp(method, "miIO.ota"))
    return rvc_rpc::start_ota(params, peer);
  if (peer && !strcmp(method, "miIO.get_ota_state"))
    return rvc_rpc::ota_reply(cJSON_CreateString(xiaomi_ota_state()));
  if (peer && !strcmp(method, "miIO.get_ota_progress"))
    return rvc_rpc::ota_reply(cJSON_CreateNumber(xiaomi_ota_progress()));
#endif
  return xiaomi_rpc::onboarding(method, params, peer);
}
} // namespace

extern "C" bool xiaomi_rpc_dispatch(uint64_t did, const char *input, char *output, size_t capacity,
                                    const char *lan_peer) {
  return xiaomi_rpc::handle(did, input, output, capacity, lan_peer, dispatch);
}
