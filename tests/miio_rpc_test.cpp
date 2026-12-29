#include "matter_factory.h"
#include "miio_wire.h"
#include "stm32_update.h"
#include "support/miio_platform.h"
#include "wifi_broker_platform.h"
#include "xdumper_ota.h"
#include "xiaomi_rpc.h"
#include <cJSON.h>
#include <cassert>
#include <cstdio>
#include <string>
extern "C" bool miio_test_dispatch(const char *, char *, size_t);
static miot_operation_t last_op;
static int32_t mcu_status;
extern "C" uint32_t mcu_link_request_tracked(miot_operation_t op, const miot_property_t *p,
                                             size_t n) {
  if (test_uart_busy)
    return 0;
  last_op = op;
  ++test_uart_batches;
  test_uart_properties += n;
  test_last_count = n;
  memcpy(test_last, p, n * sizeof(*p));
  return test_uart_batches;
}
static bool hold_result;
extern "C" bool mcu_link_take_result(uint32_t, miot_tracked_result_t *r) {
  if (hold_result)
    return false;
  r->outcome = test_outcome;
  memset(r->status, 0, sizeof(r->status));
  r->status[0] = mcu_status;
  return true;
}
extern "C" void mcu_link_abandon_result(uint32_t) {}
// A link that answers some items itself, as main/miot_map_3h.c does for a value the line cannot
// carry: siid 99 stands for such an item, and only the two toggles go on the line as actions. The
// RPC layer must give each refused item its code and still relay the rest.
extern "C" int32_t mcu_link_refusal(miot_operation_t op, const miot_property_t *p) {
  if (miot_private_air(p))
    return -4004;
  if (op == MIOT_ACTION)
    return p->siid == 8 && (p->piid == 1 || p->piid == 2) ? 0 : -4003;
  if (p->siid != 99)
    return 0;
  return op == MIOT_GET ? -4001 : -4003;
}
extern "C" bool mcu_link_get(uint16_t, uint16_t, miot_mb3_value_t *v) {
  strcpy(v->lexical, "42");
  return true;
}
static unsigned ota_calls;
static bool app_ota_same;
extern "C" bool xiaomi_ota_start(const char *, const char *, bool same_version) {
  app_ota_same = same_version;
  ++ota_calls;
  return true;
}
static unsigned backup_calls;
static bool backup_refused;
extern "C" bool xiaomi_xdumper_start(const char *url, const char *md5) {
  ++backup_calls;
  assert(!strcmp(url, "http://192.168.1.10:8000/synthetic.bin"));
  assert(!strcmp(md5, "0123456789abcdef0123456789abcdef"));
  return !backup_refused;
}
static const char *app_ota_state = "idle";
extern "C" const char *xiaomi_ota_state() { return app_ota_state; }
extern "C" unsigned xiaomi_ota_progress() { return 0; }
// The MCU update job (main/stm32_update.h), recorded.
static struct {
  unsigned calls;
  std::string url, sha;
  stm32_update_kind_t kind;
  bool install, replace, without_backup, refuse;
  const char *state;
  uint32_t stored[3];
} mcu;
extern "C" bool stm32_update_start(const char *url, const char *sha, stm32_update_kind_t kind,
                                   bool install, bool replace, bool without_backup) {
  ++mcu.calls;
  mcu.url = url ? url : "(stored)";
  mcu.sha = sha ? sha : "";
  mcu.kind = kind;
  mcu.install = install;
  mcu.replace = replace;
  mcu.without_backup = without_backup;
  return !mcu.refuse;
}
static unsigned kept; // the owner chose the controller firmware (main/mcu_auto.h)
extern "C" void mcu_auto_keep(void) { ++kept; }
extern "C" const char *stm32_update_state() { return mcu.state; }
extern "C" unsigned stm32_update_progress() { return 37; }
extern "C" stm32_update_result_t stm32_update_last_result() { return STM32_UPDATE_E_VERIFY; }
extern "C" stm32_update_boot_t stm32_update_boot() { return STM32_UPDATE_BOOT_MISMATCH; }
extern "C" bool stm32_update_store_verify(stm32_update_kind_t kind, uint32_t *length, uint8_t *) {
  *length = mcu.stored[kind - 1];
  return *length != 0;
}
// The factory data's side of the onboarding payload (main/matter_factory.h). Published example
// values of the Matter SDK (passcode 20202021, discriminator 3840), never a unit's.
static bool onboarding_available;
static unsigned onboarding_calls, onboarding_fabrics;
extern "C" bool matter_factory_onboarding(matter_onboarding_t *out) {
  ++onboarding_calls;
  memset(out, 0, sizeof(*out));
  if (!onboarding_available)
    return false;
  strcpy(out->qr, "MT:634J0GSY00KA0648G00");
  strcpy(out->manual, "34970112332");
  out->discriminator = 3840;
  out->fabrics = (uint8_t)onboarding_fabrics;
  return true;
}
static bool renew_fails;
static unsigned renewals;
extern "C" bool matter_factory_renew() {
  ++renewals;
  return !renew_fails;
}
extern "C" bool miio_test_dispatch_cloud(const char *, char *, size_t);
// The shared LAN downloader checks the companion separately from normal upgrades.
static void backup_identity() {
  const char companion[32] = "xdumper-matter";
  const char stock_dumper[32] = "ble-dumper";
  const char version[32] = "0.9.1";
  char unterminated[32];
  memset(unterminated, 'x', sizeof(unterminated));
  assert(xdumper::version_ok(true, 9001, 9001));
  assert(!xdumper::version_ok(true, 9000, 9001));
  assert(!xdumper::version_ok(true, 9002, 9001));
  assert(!xdumper::version_ok(true, 0, 0));
  assert(xdumper::version_ok(false, 9002, 9001));
  assert(!xdumper::version_ok(false, 9001, 9001));
  assert(!xdumper::version_ok(false, 9000, 9001));
  // Asked for in words, the same version is taken again. An older one never is.
  assert(xdumper::version_ok(false, 9001, 9001, true) &&
         xdumper::version_ok(false, 9002, 9001, true));
  assert(!xdumper::version_ok(false, 9000, 9001, true) && !xdumper::version_ok(false, 0, 0, true));
  const char projects[][32] = {"airpurifier_3h_matter", "robot_rvc_matter"};
  for (const auto &running : projects) {
    assert(xdumper::descriptor_ok(true, companion, version, running, version));
    assert(!xdumper::descriptor_ok(true, stock_dumper, version, running, version));
    assert(!xdumper::descriptor_ok(true, running, version, running, version));
    assert(!xdumper::descriptor_ok(true, companion, version, running, "0.9.2"));
    assert(!xdumper::descriptor_ok(true, unterminated, version, running, version));
    assert(!xdumper::descriptor_ok(true, companion, unterminated, running, version));
    assert(!xdumper::descriptor_ok(false, companion, version, running, version));
    assert(xdumper::descriptor_ok(false, running, version, running, version));
  }
  assert(!xdumper::descriptor_ok(false, projects[0], version, projects[1], version));
  // After ESP-IDF verification, the downloader rechecks the signed descriptor against
  // the running version without writing a normal OTA identity record.
  assert(xdumper::descriptor_ok(true, companion, version, nullptr, version));
  puts("PASS XDUMPER companion identity and same-version maintenance, newer normal upgrades only");
}

static void backup_rpc() {
  const unsigned previous_ota = ota_calls;
  const unsigned previous_mcu = mcu.calls;
  char output[MIIO_JSON_MAX + 1];
  auto start = [&](const char *extra, const char *peer = "192.168.1.10") {
    const std::string request = R"({"id":81,"method":"miIO.xdumper","params":{"install":1,)"
                                R"("file_md5":"0123456789abcdef0123456789abcdef",)"
                                R"("app_url":"http://192.168.1.10:8000/synthetic.bin")" +
                                std::string(extra) + "}}";
    assert(!xiaomi_rpc_request_reads_only(request.c_str()));
    assert(xiaomi_rpc_dispatch(1, request.c_str(), output, sizeof(output), peer));
    return std::string(output);
  };
  test_other = BOOT_HEALTH_OTHER_PREVIOUS;
  assert(start("", nullptr).find("-32601") != std::string::npos);
  assert(start("", "192.168.1.11").find("-32602") != std::string::npos);
  assert(start(R"(,"mcu_url":"not-used")").find("-32602") != std::string::npos);
  assert(start(R"(,"restore_stock":true)").find("-32602") != std::string::npos);
  const char *accepted = R"({"result":["ok"],"id":81})";
  test_other = BOOT_HEALTH_OTHER_UNKNOWN;
  assert(start("") == accepted);
  test_other = BOOT_HEALTH_OTHER_STOCK;
  assert(start("") == accepted);
  assert(start(R"(,"replace_stock":false)") == accepted);
  assert(backup_calls == 3);
  test_pending = true;
  assert(start("").find("on trial") != std::string::npos);
  assert(start(R"(,"replace_stock":true)").find("on trial") != std::string::npos);
  assert(backup_calls == 3);
  test_pending = false;
  assert(start(R"(,"replace_stock":true)") == accepted);
  test_other = BOOT_HEALTH_OTHER_PREVIOUS;
  assert(start("") == accepted);
  test_other = BOOT_HEALTH_OTHER_NONE;
  assert(start("") == accepted);
  backup_refused = true;
  assert(start("").find("-32000") != std::string::npos);
  backup_refused = false;
  assert(backup_calls == 7 && ota_calls == previous_ota && mcu.calls == previous_mcu);
  puts("PASS 3H XDUMPER owner LAN admission, Stock slot replacement and maintenance request");
}

// MCU images: `miIO.ota` with `mcu_url`, `mcu.install` and `mcu.get_update`, for an authenticated
// LAN caller that hosts the image itself, and for nobody else.
static void mcu_images() {
  char output[MIIO_JSON_MAX + 1];
  const std::string digest(64, 'a');
  auto ota = [&](const std::string &fields) {
    return "{\"id\":40,\"method\":\"miIO.ota\",\"params\":{\"mcu_url\":"
           "\"http://192.168.1.10:8000/mcu.bin\"" +
           fields + "}}";
  };
  const std::string good = ota(",\"file_sha256\":\"" + digest + "\",\"install\":1");
  // The Cloud, and a LAN caller that points at another host: no job.
  assert(xiaomi_rpc_dispatch(1, good.c_str(), output, sizeof(output), nullptr));
  assert(strstr(output, "error") && !mcu.calls);
  assert(xiaomi_rpc_dispatch(1, good.c_str(), output, sizeof(output), "192.168.1.11"));
  assert(strstr(output, "error") && !mcu.calls);
  assert(xiaomi_rpc_dispatch(1, good.c_str(), output, sizeof(output), "192.168.1.10"));
  assert(!strcmp(output, "{\"result\":[\"ok\"],\"id\":40}") && mcu.calls == 1 && ota_calls == 4);
  assert(mcu.url == "http://192.168.1.10:8000/mcu.bin" && mcu.sha == digest);
  assert(mcu.kind == STM32_UPDATE_APP && mcu.install && !mcu.replace && !mcu.without_backup);
  assert(kept);
  // The kinds, and the two switches.
  const std::string stock = ota(",\"file_sha256\":\"" + digest +
                                "\",\"install\":0,"
                                "\"mcu_kind\":\"stock\",\"replace\":true");
  assert(xiaomi_rpc_dispatch(1, stock.c_str(), output, sizeof(output), "192.168.1.10"));
  assert(mcu.calls == 2 && mcu.kind == STM32_UPDATE_STOCK && !mcu.install && mcu.replace);
  const std::string eeprom = ota(",\"file_sha256\":\"" + digest +
                                 "\",\"install\":0,"
                                 "\"mcu_kind\":\"eeprom\"");
  assert(xiaomi_rpc_dispatch(1, eeprom.c_str(), output, sizeof(output), "192.168.1.10"));
  assert(mcu.calls == 3 && mcu.kind == STM32_UPDATE_EEPROM && !mcu.replace);
  const std::string bare = ota(",\"file_sha256\":\"" + digest +
                               "\",\"install\":1,"
                               "\"mcu_kind\":\"app\",\"without_backup\":true");
  assert(xiaomi_rpc_dispatch(1, bare.c_str(), output, sizeof(output), "192.168.1.10"));
  assert(mcu.calls == 4 && mcu.kind == STM32_UPDATE_APP && mcu.without_backup);
  // Malformed: no digest, no install, an EEPROM to install, an unknown kind, a kind that is not
  // a string, and an application image in the same request.
  for (const std::string &fields :
       {std::string(",\"install\":1"), ",\"file_sha256\":\"" + digest + "\"",
        ",\"file_sha256\":\"" + digest + "\",\"install\":1,\"mcu_kind\":\"eeprom\"",
        ",\"file_sha256\":\"" + digest + "\",\"install\":1,\"mcu_kind\":\"boot\"",
        ",\"file_sha256\":\"" + digest + "\",\"install\":1,\"mcu_kind\":2",
        ",\"file_sha256\":\"" + digest + "\",\"install\":2",
        ",\"file_sha256\":\"" + digest +
            "\",\"install\":1,\"app_url\":"
            "\"http://192.168.1.10:8000/"
            "image.bin\",\"file_md5\":\"0123456789abcdef0123456789abcdef\""}) {
    assert(xiaomi_rpc_dispatch(1, ota(fields).c_str(), output, sizeof(output), "192.168.1.10"));
    assert(strstr(output, "-32602") && mcu.calls == 4);
  }
  // A job that cannot be taken now.
  mcu.refuse = true;
  assert(xiaomi_rpc_dispatch(1, good.c_str(), output, sizeof(output), "192.168.1.10"));
  assert(strstr(output, "-32000") && mcu.calls == 5);
  mcu.refuse = false;

  // Offering what is stored: the way to this project's firmware again, and the way back.
  const char *back = "{\"id\":41,\"method\":\"mcu.install\",\"params\":{\"image\":\"stock\"}}";
  const char *missing = "{\"error\":{\"code\":-32601,\"message\":\"Method not implemented\"},"
                        "\"id\":41}";
  assert(xiaomi_rpc_dispatch(1, back, output, sizeof(output), nullptr));
  assert(!strcmp(output, missing) && mcu.calls == 5);
  assert(xiaomi_rpc_dispatch(1, back, output, sizeof(output), "192.168.1.10"));
  assert(!strcmp(output, "{\"result\":[\"ok\"],\"id\":41}") && mcu.calls == 6);
  assert(mcu.url == "(stored)" && mcu.kind == STM32_UPDATE_STOCK && mcu.install);
  assert(xiaomi_rpc_dispatch(1,
                             "{\"id\":41,\"method\":\"mcu.install\",\"params\":{\"image\":"
                             "\"app\",\"without_backup\":true}}",
                             output, sizeof(output), "192.168.1.10"));
  assert(mcu.calls == 7 && mcu.kind == STM32_UPDATE_APP && mcu.without_backup);
  for (const char *bad :
       {"{\"id\":41,\"method\":\"mcu.install\",\"params\":{\"image\":\"eeprom\"}}",
        "{\"id\":41,\"method\":\"mcu.install\",\"params\":{}}",
        "{\"id\":41,\"method\":\"mcu.install\"}"}) {
    assert(xiaomi_rpc_dispatch(1, bad, output, sizeof(output), "192.168.1.10"));
    assert(strstr(output, "-32602") && mcu.calls == 7);
  }

  // The state: in the words of the application's update while an MCU job runs or failed last,
  // and with its reason and the stored images for the LAN caller.
  const char *state = "{\"id\":42,\"method\":\"miIO.get_ota_state\"}";
  const char *progress = "{\"id\":42,\"method\":\"miIO.get_ota_progress\"}";
  const char *report = "{\"id\":42,\"method\":\"mcu.get_update\"}";
  assert(xiaomi_rpc_dispatch(1, state, output, sizeof(output), nullptr));
  assert(!strcmp(output, "{\"result\":[\"idle\"],\"id\":42}"));
  assert(xiaomi_rpc_dispatch(1, progress, output, sizeof(output), nullptr));
  assert(!strcmp(output, "{\"result\":[0],\"id\":42}"));
  mcu.stored[0] = 0x9A04;
  mcu.stored[2] = 0x2000;
  assert(xiaomi_rpc_dispatch(1, report, output, sizeof(output), "192.168.1.10"));
  assert(!strcmp(
      output,
      "{\"result\":{\"state\":\"idle\",\"progress\":37,\"result\":5,\"boot\":5,\"app\":39428,"
      "\"stock\":0,\"eeprom\":8192},\"id\":42}"));
  mcu.state = "installing";
  assert(xiaomi_rpc_dispatch(1, state, output, sizeof(output), nullptr));
  assert(!strcmp(output, "{\"result\":[\"installing\"],\"id\":42}"));
  assert(xiaomi_rpc_dispatch(1, progress, output, sizeof(output), nullptr));
  assert(!strcmp(output, "{\"result\":[37],\"id\":42}"));
  assert(xiaomi_rpc_dispatch(1, report, output, sizeof(output), "192.168.1.10"));
  assert(!strcmp(output,
                 "{\"result\":{\"state\":\"installing\",\"progress\":37,\"result\":5,\"boot\":5},"
                 "\"id\":42}")); // the store is the job's while it runs
  assert(xiaomi_rpc_dispatch(1, report, output, sizeof(output), nullptr));
  assert(strstr(output, "-32601"));
  // An MCU job that failed is reported until the application's own update is under way.
  mcu.state = "failed";
  assert(xiaomi_rpc_dispatch(1, state, output, sizeof(output), nullptr));
  assert(!strcmp(output, "{\"result\":[\"failed\"],\"id\":42}"));
  app_ota_state = "downloading";
  assert(xiaomi_rpc_dispatch(1, state, output, sizeof(output), nullptr));
  assert(!strcmp(output, "{\"result\":[\"downloading\"],\"id\":42}"));
  assert(xiaomi_rpc_dispatch(1, progress, output, sizeof(output), nullptr));
  assert(!strcmp(output, "{\"result\":[0],\"id\":42}"));
  app_ota_state = "idle";
  mcu.state = nullptr;
}
static void onboarding_method() {
  const char *request = "{\"id\":30,\"method\":\"matter.get_onboarding\"}";
  const char *missing = "{\"error\":{\"code\":-32601,\"message\":\"Method not implemented\"},"
                        "\"id\":30}";
  char output[MIIO_JSON_MAX + 1];
  // A record that cannot be read: the method does not exist, exactly as any unknown method
  // does not.
  onboarding_available = false;
  assert(miio_test_dispatch(request, output, sizeof(output)) && !strcmp(output, missing));
  assert(miio_test_dispatch("{\"id\":30,\"method\":\"matter.no_such_method\"}", output,
                            sizeof(output)) &&
         !strcmp(output, missing));
  // With a record, for an authenticated LAN caller.
  onboarding_available = true;
  onboarding_fabrics = 0;
  assert(miio_test_dispatch(request, output, sizeof(output)));
  assert(!strcmp(output, "{\"result\":{\"qr\":\"MT:634J0GSY00KA0648G00\",\"manual\":"
                         "\"34970112332\",\"discriminator\":3840,\"commissioned\":false,"
                         "\"fabrics\":0},\"id\":30}"));
  // Still readable once commissioned: the token holder is the owner (docs/SECURITY_NOTES.md).
  onboarding_fabrics = 2;
  assert(miio_test_dispatch(request, output, sizeof(output)));
  assert(strstr(output, "\"commissioned\":true,\"fabrics\":2") && strstr(output, "\"qr\":\"MT:"));
  // Parameters are not needed and not interpreted.
  assert(miio_test_dispatch("{\"id\":31,\"method\":\"matter.get_onboarding\",\"params\":[]}",
                            output, sizeof(output)) &&
         strstr(output, "\"manual\":\"34970112332\""));
  // The Cloud path has no such method, and the record is not even read for it.
  unsigned calls = onboarding_calls;
  assert(miio_test_dispatch_cloud(request, output, sizeof(output)) && !strcmp(output, missing));
  assert(onboarding_calls == calls);
  // A reply that does not fit is no reply, not a truncated payload.
  char small[64];
  assert(!miio_test_dispatch(request, small, sizeof(small)));
  // Nothing of it in the device information, for either caller.
  for (bool cloud : {false, true}) {
    const char *info = "{\"id\":32,\"method\":\"miIO.info\"}";
    assert((cloud ? miio_test_dispatch_cloud : miio_test_dispatch)(info, output, sizeof(output)));
    for (const char *word : {"MT:", "34970112332", "3840", "qr", "manual", "discriminator",
                             "passcode", "onboarding", "token"})
      assert(!strstr(output, word));
    assert(strstr(output, "\"model\":\"zhimi.airpurifier.mb3\""));
    // The state of the boot health check is in it, as main/boot_health.h words it.
    test_boot = cloud ? "trial-request" : "confirmed";
    assert((cloud ? miio_test_dispatch_cloud : miio_test_dispatch)(info, output, sizeof(output)));
    assert(strstr(output, cloud ? "\"boot\":\"trial-request\"," : "\"boot\":\"confirmed\","));
  }
  assert(onboarding_calls == calls + 1);
}
// matter.reset_onboarding: the owner of the payload asks for a new one. LAN only, with the current
// manual code, with keep_fabrics once commissioned, never during a trial or an update; the restart
// is admitted before anything is marked.
static void reset_onboarding_method() {
  char output[MIIO_JSON_MAX + 1];
  const char *good = "{\"id\":60,\"method\":\"matter.reset_onboarding\",\"params\":{\"confirm\":"
                     "\"34970112332\"}}";
  const char *missing = "{\"error\":{\"code\":-32601,\"message\":\"Method not implemented\"},"
                        "\"id\":60}";
  onboarding_available = true;
  onboarding_fabrics = 0;
  test_restarts = renewals = 0;
  // The Cloud has no such method, and nothing is read or changed for it.
  unsigned calls = onboarding_calls;
  assert(miio_test_dispatch_cloud(good, output, sizeof(output)) && !strcmp(output, missing));
  assert(onboarding_calls == calls && !renewals && !test_restarts);
  // No readable record: no method, as for matter.get_onboarding.
  onboarding_available = false;
  assert(miio_test_dispatch(good, output, sizeof(output)) && !strcmp(output, missing));
  onboarding_available = true;
  // Malformed, or not the current code: nothing happens.
  for (const char *params :
       {"", ",\"params\":[]", ",\"params\":{}", ",\"params\":{\"confirm\":34970112332}",
        ",\"params\":{\"confirm\":\"3497-011-2332\"}", ",\"params\":{\"confirm\":\"34970112331\"}",
        ",\"params\":{\"confirm\":\"34970112332\",\"keep_fabrics\":1}"}) {
    std::string request =
        std::string("{\"id\":61,\"method\":\"matter.reset_onboarding\"") + params + "}";
    assert(miio_test_dispatch(request.c_str(), output, sizeof(output)) && strstr(output, "-32602"));
  }
  assert(!renewals && !test_restarts);
  // The owner's request: a restart in four seconds, the record marked for the next start.
  assert(miio_test_dispatch(good, output, sizeof(output)));
  assert(!strcmp(output, "{\"result\":{\"fabrics\":0,\"restart\":4},\"id\":60}"));
  assert(renewals == 1 && test_restarts == 1);
  // Commissioned: refused without keep_fabrics, or with it false; with it, the fabrics stay.
  onboarding_fabrics = 2;
  for (const char *keep : {"", ",\"keep_fabrics\":false"}) {
    std::string request = std::string("{\"id\":62,\"method\":\"matter.reset_onboarding\","
                                      "\"params\":{\"confirm\":\"34970112332\"") +
                          keep + "}}";
    assert(miio_test_dispatch(request.c_str(), output, sizeof(output)));
    assert(strstr(output, "-32602") && strstr(output, "keep_fabrics"));
  }
  assert(renewals == 1 && test_restarts == 1);
  const char *kept = "{\"id\":63,\"method\":\"matter.reset_onboarding\",\"params\":{\"confirm\":"
                     "\"34970112332\",\"keep_fabrics\":true}}";
  assert(miio_test_dispatch(kept, output, sizeof(output)));
  assert(!strcmp(output, "{\"result\":{\"fabrics\":2,\"restart\":4},\"id\":63}"));
  assert(renewals == 2 && test_restarts == 2);
  // On trial, during an update of either kind, without an admitted restart: nothing is marked.
  test_pending = true;
  assert(miio_test_dispatch(kept, output, sizeof(output)) && strstr(output, "on trial"));
  test_pending = false;
  app_ota_state = "downloading";
  assert(miio_test_dispatch(kept, output, sizeof(output)) && strstr(output, "update is running"));
  app_ota_state = "failed";
  mcu.state = "installing";
  assert(miio_test_dispatch(kept, output, sizeof(output)) && strstr(output, "update is running"));
  mcu.state = "failed";
  test_restart_refused = true;
  assert(miio_test_dispatch(kept, output, sizeof(output)) && strstr(output, "No restart"));
  test_restart_refused = false;
  assert(renewals == 2 && test_restarts == 2);
  // A failed update is over: the request is served.
  assert(miio_test_dispatch(kept, output, sizeof(output)) && strstr(output, "\"restart\":4"));
  app_ota_state = "idle";
  mcu.state = nullptr;
  // The record cannot be marked: the restart was admitted and happens, unchanged.
  renew_fails = true;
  assert(miio_test_dispatch(kept, output, sizeof(output)) && strstr(output, "-32000") &&
         strstr(output, "unchanged"));
  renew_fails = false;
  assert(renewals == 4 && test_restarts == 4);
  // Nothing of the code in the answer.
  assert(!strstr(output, "3497") && !strstr(output, "MT:"));
  onboarding_fabrics = 0;
}
// boot.select_other: the other application slot, for an authenticated LAN caller, only for the
// image the caller names and only when it is bootable.
static void select_other_method() {
  char output[MIIO_JSON_MAX + 1];
  const char *stock = "{\"id\":70,\"method\":\"boot.select_other\",\"params\":{\"image\":"
                      "\"stock\"}}";
  const char *previous = "{\"id\":71,\"method\":\"boot.select_other\",\"params\":{\"image\":"
                         "\"previous\"}}";
  test_restarts = test_selections = test_other_calls = 0;
  test_other = BOOT_HEALTH_OTHER_STOCK;
  assert(miio_test_dispatch_cloud(stock, output, sizeof(output)) && strstr(output, "-32601"));
  assert(!test_other_calls && !test_selections && !test_restarts);
  for (const char *params : {"", ",\"params\":[]", ",\"params\":{}", ",\"params\":{\"image\":1}",
                             ",\"params\":{\"image\":\"app\"}"}) {
    std::string request = std::string("{\"id\":72,\"method\":\"boot.select_other\"") + params + "}";
    assert(miio_test_dispatch(request.c_str(), output, sizeof(output)) && strstr(output, "-32602"));
  }
  assert(!test_other_calls && !test_selections && !test_restarts);
  // The manufacturer's image in the other slot.
  assert(miio_test_dispatch(stock, output, sizeof(output)));
  assert(!strcmp(output, "{\"result\":{\"image\":\"stock\",\"version\":\"synthetic 1.0\","
                         "\"restart\":4},\"id\":70}"));
  assert(test_selections == 1 && test_restarts == 1 && test_forgot);
  assert(miio_test_dispatch(previous, output, sizeof(output)) && strstr(output, "another project"));
  // An image of this project.
  test_other = BOOT_HEALTH_OTHER_PREVIOUS;
  assert(miio_test_dispatch(stock, output, sizeof(output)) && strstr(output, "of this project"));
  assert(miio_test_dispatch(previous, output, sizeof(output)) &&
         strstr(output, "\"image\":\"previous\""));
  assert(test_selections == 2 && test_restarts == 2 && !test_forgot);
  // Another project's image that was not recorded as the stock firmware: only when forced.
  test_other = BOOT_HEALTH_OTHER_UNKNOWN;
  assert(miio_test_dispatch(stock, output, sizeof(output)) && strstr(output, "force true"));
  assert(miio_test_dispatch(previous, output, sizeof(output)) && strstr(output, "another project"));
  assert(test_selections == 2 && test_restarts == 2);
  const char *forced = "{\"id\":73,\"method\":\"boot.select_other\",\"params\":{\"image\":"
                       "\"stock\",\"force\":true}}";
  assert(miio_test_dispatch(forced, output, sizeof(output)) &&
         strstr(output, "\"image\":\"stock\""));
  assert(test_selections == 3 && test_restarts == 3 && test_forgot);
  test_selections = test_restarts = 2;
  // Refused: nothing bootable, a trial, an update, no restart admitted.
  test_other = BOOT_HEALTH_OTHER_NONE;
  assert(miio_test_dispatch(previous, output, sizeof(output)) && strstr(output, "no bootable"));
  test_other = BOOT_HEALTH_OTHER_STOCK;
  test_pending = true;
  assert(miio_test_dispatch(stock, output, sizeof(output)) && strstr(output, "on trial"));
  test_pending = false;
  app_ota_state = "installing";
  assert(miio_test_dispatch(stock, output, sizeof(output)) && strstr(output, "update is running"));
  app_ota_state = "idle";
  mcu.state = "downloading";
  assert(miio_test_dispatch(stock, output, sizeof(output)) && strstr(output, "update is running"));
  mcu.state = nullptr;
  test_restart_refused = true;
  assert(miio_test_dispatch(stock, output, sizeof(output)) && strstr(output, "No restart"));
  test_restart_refused = false;
  assert(test_selections == 2 && test_restarts == 2);
  // The selection fails after the restart was admitted: the unit restarts into this image.
  test_select_fails = true;
  assert(miio_test_dispatch(stock, output, sizeof(output)) && strstr(output, "unchanged"));
  test_select_fails = false;
  assert(test_selections == 3 && test_restarts == 3);
}
// The broker's side of the Cloud's unbind (main/wifi_broker_platform.h).
static bool forget_fails;
static unsigned forgotten;
extern "C" bool wifi_broker_forget_account() {
  ++forgotten;
  return !forget_fails;
}
// The binding methods: acknowledged from either side; miIO.restore unbinds from the Cloud only,
// and it and miIO.reboot restart the unit.
static void binding_methods() {
  char output[MIIO_JSON_MAX + 1];
  const auto restarts = test_restarts;
  const auto calls = onboarding_calls;
  for (const char *method : {"miIO.bind_stat", "user.bind_key"}) {
    std::string request = std::string("{\"id\":80,\"method\":\"") + method + "\"}";
    assert(miio_test_dispatch(request.c_str(), output, sizeof(output)));
    assert(!strcmp(output, "{\"result\":[\"ok\"],\"id\":80}"));
    assert(miio_test_dispatch_cloud(request.c_str(), output, sizeof(output)));
    assert(!strcmp(output, "{\"result\":[\"ok\"],\"id\":80}"));
  }
  const char *setup = R"({"id":80,"method":"miIO.config_router","params":{}})";
  assert(miio_test_dispatch(setup, output, sizeof(output)) && strstr(output, "-32601"));
  assert(miio_test_dispatch_cloud(setup, output, sizeof(output)) && strstr(output, "-32601"));
  assert(!forgotten && test_restarts == restarts && onboarding_calls == calls);
  const char *restore = "{\"id\":81,\"method\":\"miIO.restore\"}";
  const char *reboot = "{\"id\":82,\"method\":\"miIO.reboot\"}";
  test_restarts = forgotten = 0;
  assert(miio_test_dispatch(restore, output, sizeof(output)) && strstr(output, "-30020"));
  assert(!test_restarts && !forgotten);
  assert(miio_test_dispatch_cloud(restore, output, sizeof(output)));
  assert(!strcmp(output, "{\"result\":[\"ok\"],\"id\":81}") && test_restarts == 1 &&
         forgotten == 1);
  assert(miio_test_dispatch(reboot, output, sizeof(output)));
  assert(!strcmp(output, "{\"result\":[\"ok\"],\"id\":82}") && test_restarts == 2 &&
         forgotten == 1);
  assert(miio_test_dispatch_cloud(reboot, output, sizeof(output)) && test_restarts == 3);
  // Refused: an update running, no restart admitted, the journal not written.
  app_ota_state = "installing";
  assert(miio_test_dispatch_cloud(restore, output, sizeof(output)) && strstr(output, "-30012"));
  app_ota_state = "idle";
  test_restart_refused = true;
  assert(miio_test_dispatch(reboot, output, sizeof(output)) && strstr(output, "-30012"));
  test_restart_refused = false;
  assert(test_restarts == 3 && forgotten == 1);
  forget_fails = true;
  assert(miio_test_dispatch_cloud(restore, output, sizeof(output)) &&
         strstr(output, "restarts bound"));
  forget_fails = false;
}
// The account over the LAN: named by the token's holder, never by the Cloud, applied by a restart.
static wifi_broker_account_t account_result = WIFI_BROKER_ACCOUNT_SET;
static uint64_t account_set;
static unsigned account_calls;
static int32_t account_offset;
extern "C" wifi_broker_account_t wifi_broker_set_account(uint64_t account, const char region[2],
                                                         int32_t gmt_offset) {
  assert(!strcmp(region, "de") || !strcmp(region, "zz"));
  account_set = account;
  account_offset = gmt_offset;
  ++account_calls;
  return account_result;
}
static void accounts() {
  char output[MIIO_JSON_MAX + 1];
  const char *good = R"({"id":90,"method":"cloud.set_account","params":{"uid":"18446744073709",)"
                     R"("region":"de","gmt_offset":7200}})";
  test_restarts = account_calls = 0;
  test_restart_refused = false;
  assert(miio_test_dispatch(good, output, sizeof(output)));
  assert(!strcmp(output, "{\"result\":[\"ok\"],\"id\":90}"));
  assert(account_set == 18446744073709ull && account_offset == 7200 && test_restarts == 1);
  assert(miio_test_dispatch_cloud(good, output, sizeof(output)) && strstr(output, "-32601"));
  for (const char *params :
       {R"({"region":"de"})", R"({"uid":5,"region":"de"})", R"({"uid":"","region":"de"})",
        R"({"uid":"0","region":"de"})", R"({"uid":"12a","region":"de"})",
        R"({"uid":"12345678901234567890","region":"de"})", R"({"uid":"5"})",
        R"({"uid":"5","region":"deu"})", R"({"uid":"5","region":"de","gmt_offset":"1"})",
        R"({"uid":"5","region":"de","gmt_offset":60000})"}) {
    std::string bad =
        std::string(R"({"id":91,"method":"cloud.set_account","params":)") + params + "}";
    assert(miio_test_dispatch(bad.c_str(), output, sizeof(output)) && strstr(output, "-32602"));
  }
  assert(account_calls == 1 && test_restarts == 1);
  account_result = WIFI_BROKER_ACCOUNT_REGION;
  assert(miio_test_dispatch(good, output, sizeof(output)) && strstr(output, "region"));
  account_result = WIFI_BROKER_ACCOUNT_BUSY;
  assert(miio_test_dispatch(good, output, sizeof(output)) && strstr(output, "Busy"));
  assert(!strstr(output, "18446744073709") && test_restarts == 1);
  app_ota_state = "installing";
  account_calls = 0;
  assert(miio_test_dispatch(good, output, sizeof(output)) && strstr(output, "-32000") &&
         !account_calls);
  app_ota_state = "idle";
  account_result = WIFI_BROKER_ACCOUNT_SET;
}
// `action`: argument-free, one UART transaction, the MCU's status in the answer; for the LAN
// caller and the Cloud alike.
static void actions() {
  char output[MIIO_JSON_MAX + 1];
  const char *toggle = "{\"id\":50,\"method\":\"action\",\"params\":{\"did\":\"call-8-1\","
                       "\"siid\":8,\"aiid\":1,\"in\":[]}}";
  test_uart_batches = test_manual = 0;
  assert(miio_test_dispatch(toggle, output, sizeof(output)));
  assert(!strcmp(output, "{\"result\":{\"did\":\"call-8-1\",\"siid\":8,\"aiid\":1,\"code\":0,"
                         "\"out\":[]},\"id\":50}"));
  assert(test_uart_batches == 1 && last_op == MIOT_ACTION && test_last_count == 1);
  assert(test_last[0].siid == 8 && test_last[0].piid == 1 && !test_last[0].value[0]);
  assert(test_manual == 1); // manual priority, as for a write
  // Without a label and without `in`, from the Cloud: the device identifier labels the answer.
  assert(miio_test_dispatch_cloud("{\"id\":51,\"method\":\"action\",\"params\":{\"siid\":8,"
                                  "\"aiid\":2}}",
                                  output, sizeof(output)));
  assert(!strcmp(output, "{\"result\":{\"did\":\"1311768467732155613\",\"siid\":8,\"aiid\":2,"
                         "\"code\":0,\"out\":[]},\"id\":51}"));
  assert(test_uart_batches == 2 && test_last[0].piid == 2);
  // The MCU's refusal is the answer's code; a result that never comes is -4004.
  mcu_status = -4005;
  assert(miio_test_dispatch(toggle, output, sizeof(output)));
  assert(strstr(output, "\"code\":-4005,\"out\":[]}"));
  mcu_status = 0;
  test_outcome = MIOT_EXPIRED;
  assert(miio_test_dispatch(toggle, output, sizeof(output)));
  assert(strstr(output, "\"code\":-4004,"));
  test_outcome = MIOT_DONE;
  hold_result = true;
  assert(miio_test_dispatch(toggle, output, sizeof(output)));
  assert(strstr(output, "\"code\":-4004,"));
  hold_result = false;
  assert(test_uart_batches == 5);
  // Nothing is sent: no admission, the filter reset and every other action, arguments, and
  // malformed requests.
  test_uart_busy = true;
  assert(miio_test_dispatch(toggle, output, sizeof(output)));
  assert(strstr(output, "-32000") && strstr(output, "UART busy"));
  test_uart_busy = false;
  test_schedule_failure = true;
  assert(miio_test_dispatch(toggle, output, sizeof(output)));
  assert(strstr(output, "-32000") && strstr(output, "Control task"));
  test_schedule_failure = false;
  for (const char *params :
       {"{\"siid\":8,\"aiid\":1,\"in\":[0]}", "{\"siid\":8,\"aiid\":1,\"in\":{}}",
        "{\"siid\":8,\"aiid\":1,\"in\":3}", "{\"siid\":8}", "{\"aiid\":1}",
        "{\"siid\":8.5,\"aiid\":1}", "{\"siid\":8,\"aiid\":65536}",
        "{\"siid\":8,\"aiid\":1,\"did\":7}", "{\"siid\":8,\"aiid\":1,\"did\":\"a\\u0001\"}",
        "{\"siid\":8,\"aiid\":1,\"did\":\"123456789012345678901234567890123\"}",
        "[{\"siid\":8,\"aiid\":1}]", "null"}) {
    std::string request =
        std::string("{\"id\":52,\"method\":\"action\",\"params\":") + params + "}";
    assert(miio_test_dispatch(request.c_str(), output, sizeof(output)));
    assert(strstr(output, "-32602"));
  }
  // An action the link does not carry, filter reset 4:1 among them, is answered with the
  // controller's code, as the stock module answers it, and never reaches the UART.
  for (const char *params : {"{\"siid\":4,\"aiid\":1,\"in\":[]}", "{\"siid\":8,\"aiid\":3}",
                             "{\"siid\":2,\"aiid\":1}"}) {
    std::string request =
        std::string("{\"id\":52,\"method\":\"action\",\"params\":") + params + "}";
    assert(miio_test_dispatch(request.c_str(), output, sizeof(output)));
    assert(strstr(output, "\"code\":-4003,") && !strstr(output, "error"));
  }
  assert(miio_test_dispatch("{\"id\":53,\"method\":\"action\"}", output, sizeof(output)));
  assert(strstr(output, "-32602") && test_uart_batches == 5 && test_manual == 5);
  // The dispatcher is free again for the next request.
  assert(miio_test_dispatch(toggle, output, sizeof(output)) && strstr(output, "\"code\":0"));
  // A write that cannot be admitted is reported the same way as an action that cannot.
  const char *aqi = "{\"id\":54,\"method\":\"set_properties\",\"params\":[{\"did\":"
                    "\"aqi_realtime_update_duration\",\"siid\":13,\"piid\":9,\"value\":5}]}";
  assert(miio_test_dispatch(aqi, output, sizeof(output)));
  assert(!strcmp(output, "{\"result\":[{\"did\":\"aqi_realtime_update_duration\",\"siid\":13,"
                         "\"piid\":9,\"code\":0}],\"id\":54}"));
  assert(last_op == MIOT_SET && !strcmp(test_last[0].value, "5"));
  // Written alone it is a client's status poll and does not take manual priority; written
  // together with a control it does.
  assert(test_manual == 6);
  assert(miio_test_dispatch("{\"id\":55,\"method\":\"set_properties\",\"params\":[{\"siid\":13,"
                            "\"piid\":9,\"value\":5},{\"siid\":2,\"piid\":2,\"value\":true}]}",
                            output, sizeof(output)));
  assert(test_manual == 7 && test_last_count == 2);
  test_uart_busy = true;
  assert(miio_test_dispatch(aqi, output, sizeof(output)) && strstr(output, "UART busy"));
  test_uart_busy = false;
  test_schedule_failure = true;
  assert(miio_test_dispatch(aqi, output, sizeof(output)) && strstr(output, "Control task"));
  test_schedule_failure = false;
}
static cJSON *call(const char *input) {
  char output[MIIO_JSON_MAX + 1];
  assert(miio_test_dispatch(input, output, sizeof(output)));
  cJSON *root = cJSON_Parse(output);
  assert(root);
  return root;
}
static cJSON *result(cJSON *root, int i) {
  return cJSON_GetArrayItem(cJSON_GetObjectItem(root, "result"), i);
}
// miIO.info (LAN and Cloud) and _otc.info carry what the stock firmware reports of the link, the
// MCU and the memory: ap with the signal alone, never the network's ssid, bssid or netif.
// A free favorite speed (10:7, Xiaomi Home's slider) reaches the MCU as the nearest of its 15;
// the answer is the MCU's.
static void favorite_speed_write() {
  cJSON *root;
  test_uart_batches = 0;
  for (auto [sent, wire] : {std::pair{"2200", "2150"},
                            {"300", "390"},
                            {"1000", "1200"},
                            {"1600", "1600"},
                            {"2201", "2201"}}) {
    std::string request = std::string("{\"id\":70,\"method\":\"set_properties\",\"params\":[{"
                                      "\"did\":\"rpm\",\"siid\":10,\"piid\":7,\"value\":") +
                          sent + "}]}";
    root = call(request.c_str());
    assert(test_last_count == 1 && test_last[0].siid == 10 && test_last[0].piid == 7 &&
           !strcmp(test_last[0].value, wire));
    assert(cJSON_GetObjectItem(result(root, 0), "code")->valueint == 0);
    cJSON_Delete(root);
  }
  // The level (10:10) goes as written.
  root = call("{\"id\":71,\"method\":\"set_properties\",\"params\":[{\"did\":\"l\",\"siid\":10,"
              "\"piid\":10,\"value\":3}]}");
  assert(!strcmp(test_last[0].value, "3"));
  cJSON_Delete(root);
}

static void link_fields() {
  char output[MIIO_JSON_MAX + 1];
  for (bool cloud : {false, true}) {
    test_associated = true;
    test_mcu_version = "0100";
    assert((cloud ? miio_test_dispatch_cloud : miio_test_dispatch)(
        "{\"id\":33,\"method\":\"miIO.info\"}", output, sizeof(output)));
    for (const char *field : {"\"ap\":{\"rssi\":-61}", "\"mcu_fw_ver\":\"0100\"",
                              "\"mmfree\":51234", "\"ipflag\":1", "\"miio_ver\":\"0.0.8\""})
      assert(strstr(output, field));
    for (const char *word : {"ssid", "bssid", "netif", "home-network", "token", "uid"})
      assert(!strstr(output, word));
    // Not associated, and an MCU that has not announced itself: neither is reported.
    test_associated = false;
    test_mcu_version = nullptr;
    assert((cloud ? miio_test_dispatch_cloud : miio_test_dispatch)(
        "{\"id\":34,\"method\":\"miIO.info\"}", output, sizeof(output)));
    assert(!strstr(output, "\"ap\"") && !strstr(output, "mcu_fw_ver") &&
           strstr(output, "\"miio_ver\":\"0.0.8\""));
  }
  // _otc.info takes the same fields (main/xiaomi_cloud.cpp).
  test_associated = true;
  test_mcu_version = "0100";
  cJSON *params = cJSON_CreateObject();
  assert(params && xiaomi_info_link_fields(params));
  char *text = cJSON_PrintUnformatted(params);
  assert(text && !strcmp(text, "{\"ap\":{\"rssi\":-61},\"mcu_fw_ver\":\"0100\",\"mmfree\":51234,"
                               "\"ipflag\":1,\"miio_ver\":\"0.0.8\"}"));
  cJSON_free(text);
  cJSON_Delete(params);
}

static void private_air_rejected() {
  char output[MIIO_JSON_MAX + 1];
  for (auto send : {miio_test_dispatch, miio_test_dispatch_cloud}) {
    for (
        auto request :
        {R"({"id":1,"method":"air_set","params":[91,57,"01"]})",
         R"({"id":2,"method":"air_get","params":[91,58]})",
         R"({"id":3,"method":"get_properties","params":[{"siid":91,"piid":54}]})",
         R"({"id":4,"method":"set_properties","params":[{"siid":91,"piid":53,"value":"010000000100000000"}]})",
         R"({"id":5,"method":"action","params":{"siid":91,"aiid":59,"in":[]}})"}) {
      assert(send(request, output, sizeof output));
      assert(strstr(output, "-32601") || strstr(output, "-4004"));
      assert(!test_uart_batches && !test_manual);
    }
  }
}

int main() {
  private_air_rejected();
  auto *root = call("{\"id\":1,\"method\":\"get_properties\",\"params\":[{\"did\":\"2-2\",\"siid\":"
                    "2,\"piid\":2}]}");
  assert(!strcmp(cJSON_GetObjectItem(result(root, 0), "did")->valuestring, "2-2"));
  assert(cJSON_GetObjectItem(result(root, 0), "code")->valueint == 0);
  assert(test_uart_batches == 1 && test_manual == 0);
  cJSON_Delete(root);
  root = call("{\"id\":2,\"method\":\"set_properties\",\"params\":[{\"did\":\"set-2-2\",\"siid\":2,"
              "\"piid\":2,\"value\":true}]}");
  assert(!strcmp(cJSON_GetObjectItem(result(root, 0), "did")->valuestring, "set-2-2"));
  assert(test_manual == 1 && !strcmp(test_last[0].value, "true"));
  cJSON_Delete(root);
  std::string request = "{\"id\":3,\"method\":\"get_properties\",\"params\":[";
  for (unsigned i = 0; i < 15; ++i) {
    if (i)
      request += ',';
    request += "{\"did\":\"property-" + std::to_string(i) +
               "\",\"siid\":2,\"piid\":" + std::to_string(i + 1) + "}";
  }
  request += "]}";
  test_uart_batches = test_uart_properties = 0;
  root = call(request.c_str());
  assert(test_uart_batches == 2 && test_uart_properties == 15);
  assert(cJSON_GetArraySize(cJSON_GetObjectItem(root, "result")) == 15);
  for (int i = 0; i < 15; ++i)
    assert(cJSON_GetObjectItem(result(root, i), "code")->valueint == 0);
  cJSON_Delete(root);
  test_uart_batches = 0;
  root = call("{\"id\":4,\"method\":\"get_properties\",\"params\":[{\"did\":\"known\",\"siid\":2,"
              "\"piid\":2},{\"did\":\"unknown\",\"siid\":99,\"piid\":1}]}");
  assert(cJSON_GetObjectItem(result(root, 0), "code")->valueint == 0);
  assert(cJSON_GetObjectItem(result(root, 1), "code")->valueint == -4001);
  assert(test_last_count == 1);
  cJSON_Delete(root);
  test_uart_batches = 0;
  root =
      call("{\"id\":5,\"method\":\"set_properties\",\"params\":[{\"did\":\"known\",\"siid\":2,"
           "\"piid\":2,\"value\":true},{\"did\":\"unknown\",\"siid\":99,\"piid\":1,\"value\":1}]}");
  // Each item has its own code: the write the link carries goes, the other is refused.
  assert(!cJSON_GetObjectItem(root, "error") && test_uart_batches == 1 && test_last_count == 1);
  assert(cJSON_GetObjectItem(result(root, 0), "code")->valueint == 0);
  assert(cJSON_GetObjectItem(result(root, 1), "code")->valueint == -4003);
  cJSON_Delete(root);
  // A value the line cannot carry is a refused value, not a malformed request.
  test_uart_batches = 0;
  root = call("{\"id\":7,\"method\":\"set_properties\",\"params\":[{\"siid\":2,\"piid\":2,"
              "\"value\":{}},{\"siid\":2,\"piid\":5}]}");
  assert(!cJSON_GetObjectItem(root, "error") && !test_uart_batches);
  assert(cJSON_GetObjectItem(result(root, 0), "code")->valueint == -4005);
  assert(cJSON_GetObjectItem(result(root, 1), "code")->valueint == -4005);
  cJSON_Delete(root);
  test_outcome = MIOT_EXPIRED;
  root = call("{\"id\":6,\"method\":\"set_properties\",\"params\":[{\"did\":\"set-2-2\",\"siid\":2,"
              "\"piid\":2,\"value\":true}]}");
  assert(cJSON_GetObjectItem(result(root, 0), "code")->valueint != 0);
  cJSON_Delete(root);
  // A result that never arrives must not hold the RPC lock.
  hold_result = true;
  test_outcome = MIOT_DONE;
  root = call("{\"id\":16,\"method\":\"set_properties\",\"params\":[{\"did\":\"stuck\",\"siid\":2,"
              "\"piid\":2,\"value\":true}]}");
  assert(cJSON_GetObjectItem(result(root, 0), "code")->valueint != 0);
  cJSON_Delete(root);
  hold_result = false;
  root = call("{\"id\":17,\"method\":\"get_properties\",\"params\":[{\"did\":\"2-2\",\"siid\":2,"
              "\"piid\":2}]}");
  assert(cJSON_GetObjectItem(result(root, 0), "code")->valueint == 0);
  cJSON_Delete(root);
  char output[MIIO_JSON_MAX + 1];
  assert(
      !miio_test_dispatch("{\"id\":1,\"id\":2,\"method\":\"miIO.info\"}", output, sizeof(output)));
  assert(!miio_test_dispatch("{\"id\":1,\"method\":\"miIO.info\"} extra", output, sizeof(output)));
  const char *ota = "{\"id\":7,\"method\":\"miIO.ota\",\"params\":{\"install\":1,"
                    "\"file_md5\":\"0123456789abcdef0123456789abcdef\","
                    "\"app_url\":\"http://192.168.1.10:8000/image.bin\"}}";
  assert(xiaomi_rpc_dispatch(1, ota, output, sizeof(output), nullptr));
  assert(strstr(output, "error") && ota_calls == 0); // Cloud cannot send a LAN GET.
  assert(xiaomi_rpc_dispatch(1, ota, output, sizeof(output), "192.168.1.11"));
  assert(strstr(output, "error") && ota_calls == 0); // No third-party LAN target.
  // The authenticated owner request may overwrite an inactive Stock slot.
  test_other = BOOT_HEALTH_OTHER_STOCK;
  assert(xiaomi_rpc_dispatch(1, ota, output, sizeof(output), "192.168.1.10"));
  assert(!strstr(output, "error") && ota_calls == 1);
  const char *replacing =
      "{\"id\":19,\"method\":\"miIO.ota\",\"params\":{\"install\":1,"
      "\"file_md5\":\"0123456789abcdef0123456789abcdef\",\"replace_stock\":true,"
      "\"app_url\":\"http://192.168.1.10:8000/image.bin\"}}";
  test_pending = true;
  assert(xiaomi_rpc_dispatch(1, ota, output, sizeof(output), "192.168.1.10"));
  assert(strstr(output, "on trial") && ota_calls == 1);
  assert(xiaomi_rpc_dispatch(1, replacing, output, sizeof(output), "192.168.1.10"));
  assert(strstr(output, "on trial") && ota_calls == 1);
  test_pending = false;
  assert(xiaomi_rpc_dispatch(1, replacing, output, sizeof(output), "192.168.1.10"));
  assert(!strstr(output, "error") && ota_calls == 2);
  // An unknown image may also be replaced by an authenticated owner update.
  test_other = BOOT_HEALTH_OTHER_UNKNOWN;
  assert(xiaomi_rpc_dispatch(1, ota, output, sizeof(output), "192.168.1.10"));
  assert(!strstr(output, "error") && ota_calls == 3);
  test_other = BOOT_HEALTH_OTHER_PREVIOUS;
  const char *again = "{\"id\":20,\"method\":\"miIO.ota\",\"params\":{\"install\":1,"
                      "\"file_md5\":\"0123456789abcdef0123456789abcdef\","
                      "\"app_url\":\"http://192.168.1.10:8000/image.bin\"}}";
  assert(xiaomi_rpc_dispatch(1, again, output, sizeof(output), "192.168.1.10"));
  assert(!strstr(output, "error") && ota_calls == 4 && !app_ota_same);
  std::string repeat = again;
  repeat.insert(repeat.find("\"install\""), "\"same_version\":true,");
  assert(xiaomi_rpc_dispatch(1, repeat.c_str(), output, sizeof(output), "192.168.1.10"));
  assert(!strstr(output, "error") && ota_calls == 5 && app_ota_same);
  repeat.replace(repeat.find("true"), 4, "1");
  assert(xiaomi_rpc_dispatch(1, repeat.c_str(), output, sizeof(output), "192.168.1.10"));
  assert(strstr(output, "-32602") && ota_calls == 5);
  --ota_calls; // the count goes on below
  test_other = BOOT_HEALTH_OTHER_STOCK;
  // Without a caller label the reply carries the 64-bit device identifier, spelled in full.
  const char *unlabelled = "{\"id\":18,\"method\":\"get_properties\",\"params\":[{\"siid\":2,"
                           "\"piid\":2}]}";
  assert(xiaomi_rpc_dispatch(UINT64_MAX, unlabelled, output, sizeof(output), nullptr));
  assert(!strcmp(output, "{\"result\":[{\"did\":\"18446744073709551615\",\"siid\":2,\"piid\":2,"
                         "\"value\":42,\"code\":0}],\"id\":18}"));
  assert(xiaomi_rpc_dispatch(4294967297u, unlabelled, output, sizeof(output), nullptr));
  assert(strstr(output, "{\"did\":\"4294967297\",\"siid\":2,"));
  assert(xiaomi_rpc_dispatch(0, unlabelled, output, sizeof(output), nullptr));
  assert(strstr(output, "{\"did\":\"0\",\"siid\":2,"));
  backup_identity();
  backup_rpc();
  mcu_images();
  onboarding_method();
  reset_onboarding_method();
  select_other_method();
  binding_methods();
  accounts();
  actions();
  link_fields();
  favorite_speed_write();
  puts("MIIO RPC correlation/batching/confirmed-result tests passed (fake UART only)");
}
