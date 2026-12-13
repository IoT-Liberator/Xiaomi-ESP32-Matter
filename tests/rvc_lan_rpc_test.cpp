// Dispatch only. The transport is represented by its authenticated LAN peer or a null Cloud peer.
// The record uses non-pairable placeholders. This test has no socket or device dependency.
#include "matter_factory.h"
#ifdef MIOT_UART_STATS
extern "C" {
#include "miot_uart.h"
}
#include "robot_link.h"
#include "rvc_spec.h"
#include "rvc_watchdog.h"
#endif
#include "xiaomi_rpc.h"
#include <cJSON.h>
#include <cassert>
#include <cstdio>
#include <cstring>

namespace {
constexpr char peer[] = "192.0.2.1";
constexpr char request[] = R"({"id":19,"method":"matter.get_onboarding"})";
constexpr char qr[] = "synthetic-qr";
constexpr char manual[] = "synthetic-manual";
unsigned reads;
bool available;
uint8_t fabrics;

cJSON *call(const char *input, const char *origin) {
  // The actual server uses one buffer for both the parsed request and the serialized reply.
  char buf[2048];
  assert(strlen(input) < sizeof(buf));
  strcpy(buf, input);
  uint32_t id;
  assert(xiaomi_rpc_request_id(buf, &id) && id == 19);
  assert(!xiaomi_rpc_request_reads_only(buf));
  assert(xiaomi_rpc_dispatch(1, buf, buf, sizeof(buf), origin));
  auto *reply = cJSON_Parse(buf);
  assert(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(reply, "id")) == id);
  return reply;
}

void absent(const char *input, const char *origin) {
  auto *reply = call(input, origin);
  auto *error = cJSON_GetObjectItemCaseSensitive(reply, "error");
  assert(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(error, "code")) == -32601);
  assert(!cJSON_GetObjectItemCaseSensitive(reply, "result"));
  cJSON_Delete(reply);
}

void present(const char *input) {
  auto *reply = call(input, peer);
  auto *result = cJSON_GetObjectItemCaseSensitive(reply, "result");
  assert(cJSON_IsObject(result) && cJSON_GetArraySize(result) == 5);
  assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(result, "qr")), qr));
  assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(result, "manual")), manual));
  assert(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(result, "discriminator")) == 42);
  assert(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(result, "fabrics")) == fabrics);
  assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(result, "commissioned")) == (fabrics > 0));
  cJSON_Delete(reply);
}
} // namespace

extern "C" bool matter_factory_onboarding(matter_onboarding_t *out) {
  ++reads;
  if (!available)
    return false;
  strcpy(out->qr, qr);
  strcpy(out->manual, manual);
  out->fabrics = fabrics;
  out->discriminator = 42;
  return true;
}

#ifdef MIOT_UART_STATS
static rvc_watchdog_report_t watchdog;
extern "C" rvc_watchdog_report_t rvc_watchdog_last() { return watchdog; }
static miot_protocol_t engine;
static uint32_t now;

extern "C" void miot_uart_get_diagnostics(miot_diagnostics_t *out) {
  miot_protocol_diagnostics(&engine, out);
  out->reference_ms = now;
}
extern "C" void robot_link_snapshot(rvc_miot_t *out) {
  out->have = miot_protocol_cached(&engine, 2, 1) ? RVC_HAVE_STATUS : 0;
}
static void feed(const char *text) {
  auto *data = reinterpret_cast<const uint8_t *>(text);
  assert(miot_protocol_feed(&engine, data, strlen(text), now) == strlen(text));
}
#endif

static void uart_stats() {
  constexpr char stats[] = R"({"id":19,"method":"rvc.get_uart_stats","params":[]})";
  absent(stats, nullptr);
#ifndef MIOT_UART_STATS
  absent(stats, peer);
  puts("PASS UART stats absent in standard builds");
#else
  miot_callbacks_t cb{};
  cb.write = [](void *, const char *, size_t) { return true; };
  cb.validate = [](void *, const miot_property_t *p) { return rvc_spec_report(p); };
  cb.event = [](void *, uint16_t s, uint16_t e, const miot_property_t *p, size_t count) {
    return rvc_spec_event(s, e, p, count);
  };
  now = UINT32_MAX - 100;
  miot_protocol_init(&engine, &cb, nullptr, now);
  auto *reply = call(stats, peer);
  auto *result = cJSON_GetObjectItemCaseSensitive(reply, "result");
  auto value = [&](const char *key) {
    return cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(result, key));
  };
  assert(value("wdt_tasks") == 0 && value("wdt_timeout_ms") == 0 && value("wdt_age_ms") == 0);
  assert(value("last_op") == -1 && value("last_outcome") == -1 && value("age_ms") == -1);
  cJSON_Delete(reply);
  reply = call(R"({"id":19,"method":"rvc.get_uart_stats","params":["command"]})", peer);
  assert(!cJSON_GetObjectItemCaseSensitive(reply, "result"));
  assert(cJSON_GetObjectItemCaseSensitive(reply, "error"));
  cJSON_Delete(reply);
  miot_property_t get{2, 1, ""};
  assert(miot_protocol_enqueue(&engine, MIOT_GET, &get, 1, now));
  feed("get_down\rresult 2 1 0 1\rproperties_changed 2 1 2\r");
  feed("event_occured 7 1 1 \"synthetic-private-map\"\revent_occured 7 3\runknown\r");
  watchdog = {RVC_WDT_CHIP, 60014, 60000};
  now = 15; // Readback age spans millisecond counter wrap.
  reply = call(stats, peer);
  result = cJSON_GetObjectItemCaseSensitive(reply, "result");
  assert(cJSON_GetArraySize(result) == 27);
  assert(value("wdt_tasks") == RVC_WDT_CHIP && value("wdt_age_ms") == 60014 &&
         value("wdt_timeout_ms") == 60000 && value("reset_reason") == 0);
  assert(value("buffer_full") == 0 && value("fifo_overflow") == 0 && value("breaks") == 0 &&
         value("parity_errors") == 0 && value("frame_errors") == 0);
  for (auto *item = result->child; item; item = item->next)
    assert(cJSON_IsNumber(item));
  assert(value("rx_lines") == 6 && value("tx_lines") == 6 && value("polls") == 1);
  assert(value("reports") == 1 && value("events") == 1 && value("malformed") == 1);
  assert(value("last_op") == MIOT_GET && value("last_outcome") == MIOT_DONE);
  assert(value("siid") == 2 && value("iid") == 1 && value("have") == RVC_HAVE_STATUS);
  assert(value("age_ms") == 116 && value("readback_seen") == 1 && value("completions") == 1);
  cJSON_Delete(reply);
  puts("PASS UART stats LAN only, numeric metadata, malformed input, event filtering and clock "
       "wrap");
#endif
}

int main() {
  uart_stats();
  available = true;
  absent(request, nullptr);
  const char *other[] = {
      "matter.reset_onboarding", "miIO.info",      "miIO.ota",       "mcu.get_update",
      "get_properties",          "set_properties", "action",         "miIO.restore",
      "boot.select_other",       "diag.get",       "miIO.bind_stat", "user.bind_key",
      "miIO.config_router"};
  for (auto *method : other) {
    char input[128];
    snprintf(input, sizeof(input), R"({"id":19,"method":"%s"})", method);
    absent(input, peer);
  }
  const char *invalid[] = {R"({"id":0,"method":"matter.get_onboarding"})",
                           R"({"id":19,"id":20,"method":"matter.get_onboarding"})",
                           R"({"id":19,"method":"matter.get_onboarding"} trailing)"};
  for (auto *input : invalid) {
    char output[512];
    uint32_t id;
    assert(!xiaomi_rpc_request_id(input, &id));
    assert(!xiaomi_rpc_dispatch(1, input, output, sizeof(output), peer));
  }
  assert(reads == 0);
  available = false;
  absent(request, peer);
  assert(reads == 1);
  available = true;
  present(request);
  fabrics = 2;
  present(R"({"id":19,"method":"matter.get_onboarding","params":[]})");
  assert(reads == 3);
  puts("MJSTG1 LAN onboarding RPC passed (synthetic record, no network)");
}
