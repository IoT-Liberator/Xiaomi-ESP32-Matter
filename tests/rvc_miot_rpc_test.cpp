// The real RVC validator, UART parser, tracked queue and dispatcher with a synthetic MCU.
// No sockets. The OTA adapter in this test records calls only.
extern "C" {
#include "miot_uart.h"
}
#include "matter_factory.h"
#include "robot_link.h"
#ifdef MIOT_UART_STATS
#include "rvc_watchdog.h"
extern "C" rvc_watchdog_report_t rvc_watchdog_last() { return {}; }
#endif
#include "xiaomi_rpc.h"
#if CONFIG_ENABLE_OTA_REQUESTOR
#include "boot_health.h"
#include "rvc_ota.h"
#include "xiaomi_services.h"
#endif
#if RVC_XIAOMI_CLOUD
#include "products/mijia.vacuum.v2/cloud_report.h"
#include "wifi_broker_platform.h"
#include "xiaomi_cloud_job.h"
#include "xiaomi_cloud_rvc.h"
#include "xiaomi_cloud_session.h"
#include "xiaomi_event_report.h"
#include "xiaomi_services.h"
#endif
#include <cJSON.h>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <memory>
#include <sstream>
#include <string>

namespace {
constexpr char peer[] = "192.168.10.5";
constexpr uint64_t unit_id = 1234567890123456789ULL;
std::string wire;
unsigned polls, get_count, sets, actions, now;
bool silence, reject;
using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;
cJSON *field(const cJSON *item, const char *name) {
  return cJSON_GetObjectItemCaseSensitive(item, name);
}
Json invoke(std::string method, std::string params = "[]", const char *from = peer) {
  auto input = "{\"id\":12,\"method\":\"" + method + "\",\"params\":" + params + "}";
  char both[2048];
  assert(input.size() < sizeof(both));
  strcpy(both, input.c_str());
  assert(xiaomi_rpc_dispatch(unit_id, both, both, sizeof(both), from));
  Json parsed(cJSON_Parse(both), cJSON_Delete);
  assert(parsed && cJSON_GetNumberValue(field(parsed.get(), "id")) == 12);
  return parsed;
}
int failure(const Json &reply) {
  assert(!field(reply.get(), "result"));
  const cJSON *code = field(field(reply.get(), "error"), "code");
  assert(cJSON_IsNumber(code));
  return code->valueint;
}
cJSON *result(const Json &reply) {
  cJSON *r = field(reply.get(), "result");
  assert(r && !field(reply.get(), "error"));
  return r;
}
cJSON *prop(const Json &reply, int index, int code = 0) {
  cJSON *item = cJSON_GetArrayItem(result(reply), index);
  assert(item && cJSON_GetNumberValue(field(item, "code")) == code);
  return item;
}
void feed(const std::string &line) { miot_uart_test_feed((line + "\r").c_str(), now); }
bool receive(void *, const char *bytes, size_t n) {
  if (!n || bytes[n - 1] != '\r')
    return false;
  wire.assign(bytes, n - 1);
  return true;
}
constexpr char status[] = R"([{"siid":2,"piid":1}])";
constexpr char edge[] = R"([{"siid":2,"piid":4,"value":3}])";
constexpr char identify[] = R"({"siid":6,"aiid":1,"in":[]})";
} // namespace

extern "C" bool matter_factory_onboarding(matter_onboarding_t *) {
  assert(false && "No setup data access expected");
  return false;
}
extern "C" void rvc_rpc_wait_step() {
  now += 20;
  miot_uart_test_tick(now);
  if (silence)
    return;
  ++polls;
  feed("get_down");
  if (wire == "down none" || wire.find("down MIIO_net_change") == 0)
    return;
  std::istringstream input(wire);
  std::string direction, operation;
  input >> direction >> operation;
  assert(direction == "down");
  const bool write = operation == "set_properties";
  const bool read = operation == "get_properties";
  assert(write || read || operation == "action");
  if (read)
    ++get_count;
  else if (write)
    ++sets;
  else
    ++actions;
  std::string reply = "result";
  unsigned s, i;
  while (input >> s >> i) {
    std::string val;
    if (write)
      input >> val;
    reply += " " + std::to_string(s) + " " + std::to_string(i);
    if (reject) {
      reply += " -4003";
      continue;
    }
    reply += " 0";
    if (read) {
      if (s == 9 && i == 3)
        reply += " 4294967295";
      else if (s == 3 && i == 1)
        reply += " 84";
      else if (s == 16)
        reply += " true";
      else if (s == 4 && i == 1)
        reply += " 0";
      else
        reply += " 1";
    }
  }
  feed(reply);
  assert(wire == "ok");
}

#if RVC_XIAOMI_CLOUD
static unsigned redraws;
static XiaomiEventReport events;
static bool cloud_online, broker_busy;
static unsigned forget_calls;
extern "C" bool wifi_broker_forget_account() {
  ++forget_calls;
  // The pending restart must exclude OTA before the journal changes.
  assert(!miot_uart_begin_maintenance());
  return !broker_busy;
}
extern "C" bool xiaomi_cloud_online() { return cloud_online; }
extern "C" void xiaomi_cloud_rvc_event(uint16_t s, uint16_t e) {
  assert(s == 7 && e == 2);
  assert(cloud_online && events.push(s, e, nullptr, 0, now));
  ++redraws;
}
#endif

#if CONFIG_ENABLE_OTA_REQUESTOR
static bool busy, kept;
static unsigned starts, restores, backups;
static bool backup_refused;
static boot_health_other_t other = BOOT_HEALTH_OTHER_STOCK;
extern "C" bool rvc_ota_busy() { return busy; }
extern "C" bool boot_health_kept() { return kept; }
extern "C" const char *boot_health_report() { return kept ? "kept-local" : "confirmed"; }
extern "C" boot_health_other_t boot_health_other(char *) { return other; }
extern "C" bool xiaomi_ota_start(const char *, const char *, bool) {
  ++starts;
  return true;
}
extern "C" bool xiaomi_xdumper_start(const char *url, const char *md5) {
  ++backups;
  assert(!strcmp(url, "http://192.168.10.5/synthetic"));
  assert(!strcmp(md5, "00000000000000000000000000000000"));
  return !backup_refused;
}
extern "C" bool rvc_restore_stock(const char *, const char *) {
  ++restores;
  return true;
}
static const char *ota_state = "idle";
extern "C" const char *xiaomi_ota_state() { return ota_state; }
extern "C" unsigned xiaomi_ota_progress() { return 0; }
static void ota() {
  const std::string params =
      R"({"app_url":"http://192.168.10.5/synthetic","file_md5":"00000000000000000000000000000000","install":1})";
  auto replace = params.substr(0, params.size() - 1) + R"(,"replace_stock":true})";
  assert(failure(invoke("miIO.ota", replace, nullptr)) == -32601);
  assert(failure(invoke("miIO.ota", "{}")) == -32602);
  assert(failure(invoke("miIO.ota", params, "192.168.10.6")) == -32602);
  auto external = params;
  external.replace(params.find(peer), strlen(peer), "192.0.2.1");
  assert(failure(invoke("miIO.ota", external, "192.0.2.1")) == -32602);
  assert(failure(invoke("miIO.ota", replace.substr(0, replace.size() - 1) +
                                        R"(,"mcu_url":"not-used"})")) == -32602);
  assert(cJSON_IsArray(result(invoke("miIO.ota", params))));
  other = BOOT_HEALTH_OTHER_UNKNOWN;
  assert(cJSON_IsArray(result(invoke("miIO.ota", params))));
  other = BOOT_HEALTH_OTHER_TRIAL;
  assert(failure(invoke("miIO.ota", params)) == -32000);
  assert(failure(invoke("miIO.ota", replace)) == -32000);
  other = BOOT_HEALTH_OTHER_STOCK;
  busy = true;
  assert(failure(invoke("miIO.ota", replace)) == -32000);
  assert(starts == 2);
  busy = false;
  assert(cJSON_IsArray(result(invoke("miIO.ota", replace))));
  other = BOOT_HEALTH_OTHER_PREVIOUS;
  assert(cJSON_IsArray(result(invoke("miIO.ota", params))));
  other = BOOT_HEALTH_OTHER_NONE;
  assert(cJSON_IsArray(result(invoke("miIO.ota", params))));
  assert(starts == 5);
  const auto restore = params.substr(0, params.size() - 1) + R"(,"restore_stock":true})";
  assert(failure(invoke("miIO.ota", restore, nullptr)) == -32601);
  assert(failure(invoke("miIO.ota", restore, "192.168.10.6")) == -32602);
  assert(failure(invoke("miIO.ota", replace.substr(0, replace.size() - 1) +
                                        R"(,"restore_stock":true})")) == -32602);
  assert(failure(invoke("miIO.ota", params.substr(0, params.size() - 1) +
                                        R"(,"restore_stock":"true"})")) == -32602);
  other = BOOT_HEALTH_OTHER_TRIAL;
  assert(failure(invoke("miIO.ota", restore)) == -32000);
  other = BOOT_HEALTH_OTHER_PREVIOUS;
  busy = true;
  assert(failure(invoke("miIO.ota", restore)) == -32000);
  busy = false;
  assert(!restores);
  assert(cJSON_IsArray(result(invoke("miIO.ota", restore))));
  assert(restores == 1 && starts == 5);
  other = BOOT_HEALTH_OTHER_UNKNOWN; // retry after an interrupted transfer
  assert(cJSON_IsArray(result(invoke("miIO.ota", restore))));
  other = BOOT_HEALTH_OTHER_TRIAL;
  kept = true;
  assert(failure(invoke("miIO.ota", replace)) == -32000);
  assert(failure(invoke("miIO.ota", restore, nullptr)) == -32601);
  assert(cJSON_IsArray(result(invoke("miIO.ota", restore))));
  kept = false;
  assert(restores == 3 && starts == 5);
  puts("PASS explicit stock restoration on owner LAN only, separate from the signed update");
  assert(failure(invoke("miIO.xdumper", replace, nullptr)) == -32601);
  assert(failure(invoke("miIO.xdumper", params, "192.168.10.6")) == -32602);
  assert(failure(invoke("miIO.xdumper", restore)) == -32602);
  assert(failure(invoke("miIO.xdumper", params.substr(0, params.size() - 1) +
                                            R"(,"mcu_url":"not-used"})")) == -32602);
  assert(failure(invoke("miIO.xdumper", replace)) == -32000); // Still on trial.
  other = BOOT_HEALTH_OTHER_UNKNOWN;
  assert(cJSON_IsArray(result(invoke("miIO.xdumper", params))));
  other = BOOT_HEALTH_OTHER_STOCK;
  assert(cJSON_IsArray(result(invoke("miIO.xdumper", params))));
  busy = true;
  assert(failure(invoke("miIO.xdumper", replace)) == -32000);
  busy = false;
  assert(backups == 2);
  assert(cJSON_IsArray(result(invoke("miIO.xdumper", replace))));
  other = BOOT_HEALTH_OTHER_PREVIOUS;
  assert(cJSON_IsArray(result(invoke("miIO.xdumper", params))));
  other = BOOT_HEALTH_OTHER_NONE;
  assert(cJSON_IsArray(result(invoke("miIO.xdumper", params))));
  backup_refused = true;
  assert(failure(invoke("miIO.xdumper", params)) == -32000);
  backup_refused = false;
  assert(backups == 6 && restores == 3 && starts == 5);
  puts("PASS MJSTG1 XDUMPER owner LAN admission, Stock slot replacement and separate backup");
  assert(failure(invoke("miIO.get_ota_progress", "[]", nullptr)) == -32601);
  assert(failure(invoke("miIO.get_ota_state", "[]", nullptr)) == -32601);
  assert(cJSON_IsArray(result(invoke("miIO.get_ota_state"))));
  assert(cJSON_IsArray(result(invoke("miIO.get_ota_progress"))));
  puts("PASS ESP-only LAN OTA admission with a fake backend and no downloads");
}
#endif

static void reads() {
  auto info = invoke("miIO.info");
  assert(!strcmp(cJSON_GetStringValue(field(result(info), "model")), "mijia.vacuum.v2"));
  assert(!field(result(info), "mac") && !field(result(info), "token"));
  auto local = invoke(
      "get_properties",
      R"([{"siid":1,"piid":1},{"siid":1,"piid":2},{"siid":1,"piid":3},{"siid":1,"piid":4},{"siid":8,"piid":1}])");
  assert(!strcmp(cJSON_GetStringValue(field(prop(local, 1), "value")), "mijia.vacuum.v2"));
  assert(!field(prop(local, 2, -4004), "value") && !field(prop(local, 4, -4003), "value"));
  assert(!polls);
  assert(xiaomi_rpc_request_reads_only(R"({"id":33,"method":"get_properties"})"));
  assert(!xiaomi_rpc_request_reads_only(R"({"id":33,"method":"set_properties"})"));
  assert(!xiaomi_rpc_request_reads_only(R"({"id":33,"method":"matter.get_onboarding"})"));
  assert(failure(invoke("get_properties", R"([{"siid":2,"piid":1},{"siid":2,"piid":1}])")) ==
         -32602);
  assert(failure(invoke("get_properties", R"([{"siid":3.1,"piid":1}])")) == -32602);
  assert(!polls);
  auto batch = invoke(
      "get_properties",
      R"([{"siid":2,"piid":1,"did":"slot"},{"siid":2,"piid":2},{"siid":3,"piid":1},{"siid":3,"piid":2},{"siid":4,"piid":1},{"siid":16,"piid":1},{"siid":9,"piid":3},{"siid":14,"piid":2},{"siid":11,"piid":2},{"siid":12,"piid":2}])");
  assert(get_count == 2 && cJSON_GetArraySize(result(batch)) == 10);
  assert(!strcmp(cJSON_GetStringValue(field(prop(batch, 0), "did")), "slot"));
  assert(!strcmp(cJSON_GetStringValue(field(prop(batch, 1), "did")), "1234567890123456789"));
  assert(cJSON_GetNumberValue(field(prop(batch, 2), "value")) == 84);
  assert(cJSON_IsFalse(field(prop(batch, 4), "value")));
  assert(cJSON_GetNumberValue(field(prop(batch, 5), "value")) == 1);
  assert(cJSON_GetNumberValue(field(prop(batch, 6), "value")) == 4294967295.);
  assert(cJSON_IsTrue(field(prop(batch, 9), "value")));
  assert(cJSON_GetNumberValue(field(prop(invoke("get_properties", status), 0), "value")) == 1);
  assert(get_count == 2);
  miot_property_t owned{2, 4, ""};
  auto ticket = miot_uart_request_tracked(MIOT_GET, &owned, 1);
  assert(ticket);
  assert(failure(invoke("get_properties", R"([{"siid":2,"piid":4}])")) == -32000);
  assert(!miot_uart_cancel_tracked(ticket));
  reject = true;
  assert(!field(prop(invoke("get_properties", R"([{"siid":9,"piid":5}])"), 0, -4003), "value"));
  reject = false;
  puts("PASS local info, validated cache, typed MIoT batches, 64-bit correlation, UART contention "
       "and refusal");
}

static void controls() {
#if RVC_MIOT_CONTROL
  assert(failure(invoke("action", R"({"siid":2,"aiid":1,"in":[1]})")) == -32602);
  assert(cJSON_GetNumberValue(field(result(invoke("action", R"({"siid":2,"aiid":3})")), "code")) ==
         -4003);
  assert(!actions);
  auto bad = invoke(
      "set_properties",
      R"([{"siid":2,"piid":1,"value":2},{"siid":4,"piid":2,"value":101},{"siid":2,"piid":4,"value":"3"}])");
  prop(bad, 0, -4003);
  prop(bad, 1, -4005);
  prop(bad, 2, -4005);
  assert(!sets);
  reject = true;
  prop(invoke("set_properties", edge), 0, -4003);
  assert(sets == 1 && !actions);
  reject = false;
  prop(invoke("set_properties", R"([{"siid":4,"piid":1,"value":true}])"), 0);
  assert(sets == 2);
  assert(cJSON_GetNumberValue(field(result(invoke("action", identify)), "code")) == 0);
  assert(actions == 1);
  silence = true;
  assert(cJSON_GetNumberValue(field(result(invoke("action", identify)), "code")) == -4004);
  silence = false;
  assert(!miot_uart_requests_pending() && actions == 1);
  puts("PASS opt-in controls, per-item refusal, no start after rejected mode, queued timeout "
       "withdrawn");
#else
  assert(failure(invoke("set_properties", edge)) == -32601);
  assert(failure(invoke("action", identify)) == -32601);
  assert(!sets && !actions);
  puts("PASS default profile denies writes and actions without touching UART");
#endif
}

static void binding_notices() {
  for (const char *method : {"miIO.bind_stat", "user.bind_key"}) {
    char both[256];
    snprintf(both, sizeof(both), R"({"id":80,"method":"%s","params":{"fixture":"ignored"}})",
             method);
    assert(!xiaomi_rpc_request_reads_only(both));
    assert(xiaomi_rpc_dispatch(unit_id, both, both, sizeof(both), peer));
    assert(!strcmp(both, R"({"result":["ok"],"id":80})"));
#if !RVC_XIAOMI_CLOUD
    assert(failure(invoke(method, "[]", nullptr)) == -32601);
#endif
  }
  assert(failure(invoke("miIO.config_router", "{}")) == -32601);
  assert(failure(invoke("miIO.config_router", "{}", nullptr)) == -32601);
  assert(!polls && !sets && !actions && !get_count);
#if RVC_XIAOMI_CLOUD
  assert(!forget_calls);
#endif
  puts("PASS LAN binding notifications acknowledge only, router setup unavailable");
}

#if RVC_XIAOMI_CLOUD
// Application-layer simulation only. The peer exchanges synthetic OTS frames in memory.
// It has no socket, trust material, factory identity or account.
struct VirtualTransport {
  uint16_t last_id{};
  uint8_t last_type{};
  std::string body;
  unsigned rpc_count{}, acks{};
  XiaomiCloudJob job{this, execute};
  XiaomiPropertyReport reporter{nullptr, rvc_rpc::sample};
  XiaomiUploads uploads{events, reporter};
  XiaomiCloudSession session{unit_id,
                             {this, send, unused_signer, info, submit, poll, cancel, report, ack}};
  static bool send(void *ctx, const uint8_t *frame, size_t n) {
    auto &self = *static_cast<VirtualTransport *>(ctx);
    assert(n >= 8);
    self.last_id = uint16_t(frame[1] << 8 | frame[2]);
    self.last_type = frame[5];
    self.body.assign(reinterpret_cast<const char *>(frame + 8), n - 8);
    return true;
  }
  static bool unused_signer(void *, const uint8_t *, uint8_t *) { return false; }
  static bool info(void *, uint32_t id, char *buf, size_t n) {
    int len = snprintf(buf, n, R"({"id":%u,"method":"_otc.info","params":{"model":"%s"}})", id,
                       MIOT_PRODUCT_MODEL);
    return len > 0 && size_t(len) < n;
  }
  static bool execute(void *ctx, const char *in, char *out, size_t n) {
    ++static_cast<VirtualTransport *>(ctx)->rpc_count;
    return xiaomi_rpc_dispatch(unit_id, in, out, n, nullptr);
  }
  static bool submit(void *ctx, const char *in) {
    return static_cast<VirtualTransport *>(ctx)->job.submit(in);
  }
  static int poll(void *ctx, char *out, size_t n) {
    auto &job = static_cast<VirtualTransport *>(ctx)->job;
    job.work();
    return job.poll(out, n);
  }
  static void cancel(void *ctx) { static_cast<VirtualTransport *>(ctx)->job.cancel(); }
  static bool report(void *ctx, uint32_t id, char *out, size_t n) {
    return static_cast<VirtualTransport *>(ctx)->uploads.build(unit_id, id, now, out, n);
  }
  static void ack(void *ctx, bool ok) {
    auto &self = *static_cast<VirtualTransport *>(ctx);
    self.uploads.acknowledge(ok);
    if (ok)
      ++self.acks;
  }
  void receive(uint16_t id, uint8_t type, const std::string &body, uint64_t t) {
    uint8_t bytes[XIAOMI_OTS_RECORD_MAX];
    size_t n = xiaomi_ots_encode(id, type, body.data(), body.size(), bytes, sizeof bytes);
    assert(n && session.feed(bytes, 3, t) && session.feed(bytes + 3, n - 3, t));
  }
  void acknowledge(uint64_t t) {
    receive(last_id, 7, "{\"id\":" + std::to_string(last_id) + ",\"result\":[\"ok\"]}", t);
  }
};
static void unlink_owner(VirtualTransport &link) {
  const auto before_sets = sets, before_actions = actions, before_polls = polls;
  const std::string unlink = R"({"id":46,"method":"miIO.restore"})";
  assert(!xiaomi_rpc_request_reads_only(unlink.c_str()));
  assert(failure(invoke("miIO.restore")) == -30020);
  assert(failure(invoke("miIO.reboot")) == -32601);
#if CONFIG_ENABLE_OTA_REQUESTOR
  busy = true;
  assert(failure(invoke("miIO.restore", "[]", nullptr)) == -30012);
  busy = false;
  ota_state = "installing";
  assert(failure(invoke("miIO.restore", "[]", nullptr)) == -30012);
  ota_state = "idle";
#endif
  assert(miot_uart_begin_maintenance());
  assert(failure(invoke("miIO.restore", "[]", nullptr)) == -30012);
  miot_uart_maintenance_blocked(false);
  assert(!forget_calls);

  miot_uart_test_time(now);
  const unsigned before = link.rpc_count;
  link.receive(107, 6, unlink, 2352);
  assert(link.session.tick(2353) && link.last_type == 7 && link.last_id == 107);
  assert(link.body == R"({"result":["ok"],"id":46})");
  const auto ack = link.body;
  link.receive(108, 6, unlink, 2354);
  assert(link.last_type == 7 && link.last_id == 108 && link.body == ack);
  assert(link.rpc_count == before + 1 && forget_calls == 1);
  assert(failure(invoke("miIO.restore", "[]", nullptr)) == -30012 && forget_calls == 1);
  miot_uart_test_time(now + 3999);
  assert(robot_link_take_lifecycle() == MIOT_LIFE_NONE);
  miot_uart_test_time(now + 4000);
  assert(robot_link_take_lifecycle() == MIOT_LIFE_REBOOT);
  robot_link_lifecycle_finished();

  // An unsuccessful broker write still leaves the reserved reboot in place.
  miot_uart_test_time(now + 30000);
  broker_busy = true;
  assert(failure(invoke("miIO.restore", "[]", nullptr)) == -30012 && forget_calls == 2);
  miot_uart_test_time(now + 34000);
  assert(robot_link_take_lifecycle() == MIOT_LIFE_REBOOT);
  robot_link_lifecycle_finished();
  broker_busy = false;
  assert(sets == before_sets && actions == before_actions && polls == before_polls);
  puts("PASS owner unlink: Cloud OTS replay, delayed reboot, LAN and busy refusals, no MCU writes");
}

static void cloud() {
  unsigned scalar_count = 0;
  for (size_t i = 0; i < XiaomiPropertyReport::MaxProperties; ++i) {
    uint16_t s, p;
    if (rvc_spec_report_at(i, &s, &p)) {
      const auto flags = rvc_spec_access(s, p);
      assert((flags & RVC_SPEC_REPORT) && (flags & RVC_SPEC_READ) && !(flags & RVC_SPEC_EVENT));
      ++scalar_count;
    }
  }
  assert(scalar_count == 23);
  VirtualTransport link;
  assert(link.session.start(0, 1700000000000));
  assert(link.last_type == 0 && link.body.substr(1) == "mijia.vacuum.v2");
  link.receive(link.last_id, 1, R"({"code":0})", 1);
  assert(link.last_type == 6 && link.body.find("mijia.vacuum.v2") != std::string::npos);
  link.acknowledge(2);
  assert(link.session.online());
  const std::string read = R"({"id":42,"method":"get_properties","params":[{"siid":3,"piid":1}]})";
  link.receive(100, 6, read, 100);
  assert(link.session.tick(101) && link.last_type == 7 && link.last_id == 100);
  Json reply(cJSON_Parse(link.body.c_str()), cJSON_Delete);
  assert(cJSON_GetNumberValue(field(prop(reply, 0), "value")) == 84);
  link.receive(101, 6, read, 102);
  assert(link.rpc_count == 1 && link.last_id == 101);
  link.receive(102, 6, R"({"id":43,"method":"matter.get_onboarding"})", 103);
  assert(link.session.tick(104) && link.last_type == 7 && link.last_id == 102);
  reply.reset(cJSON_Parse(link.body.c_str()));
  assert(failure(reply) == -32601);
#if RVC_MIOT_CONTROL
  const auto before = actions;
  const std::string action = R"({"id":44,"method":"action","params":{"siid":6,"aiid":1,"in":[]}})";
  link.receive(103, 6, action, 105);
  assert(link.session.tick(106) && link.last_type == 7 && link.last_id == 103);
  reply.reset(cJSON_Parse(link.body.c_str()));
  assert(cJSON_GetNumberValue(field(result(reply), "code")) == 0);
  link.receive(104, 6, action, 107);
  assert(link.last_id == 104 && actions == before + 1);
#else
  assert(failure(invoke("action", identify, nullptr)) == -32601);
  assert(failure(invoke("set_properties", edge, nullptr)) == -32601);
#endif
#if CONFIG_ENABLE_OTA_REQUESTOR
  // Use the same valid payload as LAN, including explicit replacement. Send
  // it through the Cloud worker and the fragmented OTS session to exercise
  // transport provenance, duplicate delivery and the reply on the wire.
  const unsigned before_ota = starts;
  const unsigned before_rpc = link.rpc_count;
  const std::string offer =
      R"({"id":45,"method":"miIO.ota","params":{"app_url":"http://192.168.10.5/synthetic",)"
      R"("file_md5":"00000000000000000000000000000000","install":1,"replace_stock":true}})";
  link.receive(105, 6, offer, 108);
  assert(link.session.tick(109) && link.last_type == 7 && link.last_id == 105);
  reply.reset(cJSON_Parse(link.body.c_str()));
  assert(failure(reply) == -32601 && link.rpc_count == before_rpc + 1);
  const auto refusal = link.body;
  link.receive(106, 6, offer, 110);
  assert(link.last_type == 7 && link.last_id == 106 && link.body == refusal);
  assert(link.rpc_count == before_rpc + 1 && starts == before_ota);
  puts("PASS synthetic Cloud OTS miIO.ota refused -32601, two replies, one RPC, zero OTA starts");
  const auto before_backup = backups;
  const std::string backup =
      R"({"id":47,"method":"miIO.xdumper","params":{"app_url":"http://192.168.10.5/synthetic",)"
      R"("file_md5":"00000000000000000000000000000000","install":1,"replace_stock":true}})";
  link.receive(109, 6, backup, 110);
  assert(link.session.tick(111) && link.last_type == 7 && link.last_id == 109);
  reply.reset(cJSON_Parse(link.body.c_str()));
  assert(failure(reply) == -32601 && link.rpc_count == before_rpc + 2);
  assert(backups == before_backup && starts == before_ota);
  puts("PASS synthetic Cloud OTS miIO.xdumper refused without starting a backup");
#endif
  const auto notices = link.rpc_count;
  const auto before_polls = polls;
  link.receive(120, 6, R"({"id":60,"method":"miIO.bind_stat"})", 111);
  assert(link.session.tick(112) && link.last_type == 7 && link.last_id == 120);
  assert(link.body == R"({"result":["ok"],"id":60})");
  link.receive(121, 6, R"({"id":61,"method":"user.bind_key","params":["ignored"]})", 113);
  assert(link.session.tick(114) && link.last_type == 7 && link.last_id == 121);
  assert(link.body == R"({"result":["ok"],"id":61})");
  assert(link.rpc_count == notices + 2 && polls == before_polls && !forget_calls);
  puts("PASS Cloud binding notifications return only an acknowledgement over synthetic OTS");
  assert(!strcmp(robot_link_network_state(true, true), "local"));
  cloud_online = true;
  assert(!strcmp(robot_link_network_state(true, true), "cloud"));
  feed(R"(event_occured 7 1 1 "synthetic-points")");
  feed(R"(event_occured 16 1 2 "synthetic-log")");
  feed("event_occured 7 2");
  assert(redraws == 1);
  assert(link.session.tick(1200) && link.last_type == 6);
  assert(link.body.find("event_occured") != std::string::npos);
  assert(link.body.find("synthetic-") == std::string::npos);
  link.acknowledge(1201);
  assert(link.session.tick(2350) && link.last_type == 6);
  assert(link.body.find("properties_changed") != std::string::npos);
  assert(link.body.find("synthetic-") == std::string::npos);
  link.acknowledge(2351);
  assert(link.acks == 2);
  unlink_owner(link);
  link.session.stop();
  puts("PASS synthetic OTS session, fragmented Cloud RPC, cache reporting, ACK, event filtering "
       "and no setup data");
}
#endif

static void timeout_in_mixed_batch() {
  assert(robot_link_init() && robot_link_start());
  miot_uart_test_io(receive, nullptr);
  miot_uart_test_time(now);
  feed("properties_changed 3 1 77");
  const auto before = now;
  silence = true;
  auto mixed = invoke("get_properties", R"([
    {"siid":2,"piid":1},{"siid":2,"piid":2},{"siid":2,"piid":4},{"siid":2,"piid":5},
    {"siid":2,"piid":6},{"siid":3,"piid":2},{"siid":4,"piid":1},{"siid":4,"piid":2},
    {"siid":1,"piid":2},{"siid":8,"piid":1},{"siid":3,"piid":1},{"siid":11,"piid":2}
  ])");
  silence = false;
  for (int i = 0; i < 8; ++i)
    prop(mixed, i, -4004);
  const auto *model = field(prop(mixed, 8), "value");
  assert(cJSON_IsString(model) && !strcmp(model->valuestring, "mijia.vacuum.v2"));
  prop(mixed, 9, -4003);
  assert(cJSON_GetNumberValue(field(prop(mixed, 10), "value")) == 77);
  prop(mixed, 11, -4004);
  assert(now - before == MIOT_RPC_MS && !miot_uart_requests_pending());
  puts("PASS local, unsupported and cached items after a full timed-out UART batch");
}

static void write_only_readback() {
  const miot_property_t pair[] = {{8, 1, "0"}, {2, 6, "3"}};
  for (size_t count : {1u, 2u}) {
    assert(robot_link_init() && robot_link_start());
    miot_uart_test_io(receive, nullptr);
    miot_uart_test_time(now);
    assert(miot_uart_request(MIOT_SET, pair, count));
    feed("get_down");
    assert(wire.find("down set_properties 8 1 0") == 0);
    now += MIOT_RPC_MS;
    miot_uart_test_tick(now);
    now += MIOT_QUARANTINE_MS;
    miot_uart_test_tick(now);
    feed("get_down");
    if (count == 1) {
      assert(wire == "down MIIO_net_change unprov" && !miot_uart_requests_pending());
    } else {
      assert(wire == "down get_properties 2 6");
    }
  }
  puts("PASS timed-out write never polls the write-only direction, still refreshes suction");
}

static void missing_mcu() {
  assert(robot_link_init() && robot_link_start());
  miot_uart_test_io(receive, nullptr);
  assert(robot_link_poll(0));
  now += MIOT_RPC_MS;
  miot_uart_test_tick(now);
  const unsigned before = now;
  auto mixed = invoke("get_properties", R"([{"siid":2,"piid":1},{"siid":1,"piid":2}])");
  assert(!field(prop(mixed, 0, -4004), "value"));
  assert(cJSON_IsString(field(prop(mixed, 1), "value")));
  assert(now == before && !miot_uart_requests_pending());
  feed("get_down");
  miot_diagnostics_t d{};
  miot_uart_get_diagnostics(&d);
  assert(d.polls == 1 && !d.readback_seen);
  const auto original = get_count;
  prop(invoke("get_properties", status), 0);
  assert(get_count == original + 1);
  assert(robot_link_poll(1));
  assert(miot_uart_requests_pending());
  puts("PASS missing MCU returns unavailable immediately, first get_down restores live reads");
}

int main() {
  assert(robot_link_init() && robot_link_start());
  miot_uart_test_io(receive, nullptr);
  binding_notices();
  reads();
  controls();
  for (const char *method :
       {"matter.get_onboarding", "rvc.get_uart_stats", "miIO.reboot", "mcu.install", "miIO.ota"}) {
    assert(failure(invoke(method, "[]", nullptr)) == -32601);
  }
  assert(failure(invoke("mcu.install")) == -32601);
#if CONFIG_ENABLE_OTA_REQUESTOR
  ota();
#else
  assert(failure(invoke("miIO.ota")) == -32601);
  assert(failure(invoke("miIO.xdumper")) == -32601);
#endif
#if RVC_XIAOMI_CLOUD
  cloud();
#else
  assert(failure(invoke("get_properties", status, nullptr)) == -32601);
  assert(failure(invoke("miIO.restore", "[]", nullptr)) == -32601);
  assert(failure(invoke("miIO.restore")) == -32601);
#endif
  now += 180001;
  miot_uart_test_time(now);
  const unsigned before = get_count;
  prop(invoke("get_properties", status), 0);
  assert(get_count == before + 1);
  write_only_readback();
  timeout_in_mixed_batch();
  missing_mcu();
#if RVC_XIAOMI_CLOUD
  // The pending refresh after the first MCU poll owns the UART.
  assert(miot_uart_requests_pending());
  assert(failure(invoke("miIO.restore", "[]", nullptr)) == -30012 && forget_calls == 2);
#endif
  puts("PASS stale property refreshed, onboarding and UART diagnostics stay LAN-only");
}
