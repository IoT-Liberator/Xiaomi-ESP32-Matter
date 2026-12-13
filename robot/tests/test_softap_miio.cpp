// Device-side configuration only. Every input is synthetic. No network or device.
#include "miio_wire.h"
#include "rvc_softap_miio.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

namespace {
using namespace rvc_softap;
using provider::Result;
constexpr uint64_t did = 1234;
constexpr uint32_t now = 750;
constexpr std::array<uint8_t, 16> key = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
constexpr deployment_region::Code saved{'s', 'g'};
constexpr deployment_region::Code invalid{'x', 'x'};
constexpr char valid[] =
    R"({"id":4,"method":"miIO.config_router","params":{"uid":1,"ssid":"e2e-ap","passwd":"e2e-pass-0001"}})";

struct Client {
  miio::Session session;
  uint8_t packet[MIIO_PACKET_MAX]{};
  size_t received = 0, reply = 0;
  Offer output{};
  void encode(const std::string &request = valid, uint32_t stamp = now, uint64_t device = did) {
    received = miio_encode(key.data(), device, stamp, request.c_str(), packet);
    assert(received);
  }
  Result exchange(size_t capacity = sizeof(packet)) {
    reply = 123;
    return session.Exchange(now, packet, received, capacity, reply, output);
  }
  void ignored() {
    assert(exchange() == Result::Ignore && !reply);
    assert(output.account == 0 && !output.wifi.ssid_size && !output.wifi.password_size);
  }
  void ok(const char *answer) {
    assert(exchange() == Result::Authorized && reply);
    uint32_t stamp;
    char json[MIIO_JSON_MAX + 1];
    assert(miio_decode(key.data(), did, packet, reply, &stamp, json));
    assert(now == stamp && !strcmp(json, answer));
  }
};

// Independent synthetic packets from Python cryptography (AES-CBC, PKCS7).
// Input is valid[] above. Response only acknowledges request 4.
void Interop() {
  constexpr uint8_t request[] = {
      0x21, 0x31, 0x00, 0x90, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0xd2, 0x00, 0x00, 0x02,
      0xee, 0xe9, 0xff, 0x11, 0xb4, 0xde, 0x60, 0xd0, 0xbe, 0x94, 0x02, 0xb5, 0x07, 0x55, 0x8b,
      0x89, 0x57, 0xab, 0x9a, 0xeb, 0x0a, 0xc6, 0x73, 0xbd, 0x51, 0x7a, 0x38, 0x81, 0xf4, 0x80,
      0xbf, 0xe3, 0x19, 0x69, 0x9f, 0x04, 0x07, 0x17, 0x06, 0xe0, 0x34, 0x52, 0x6b, 0xe6, 0x0c,
      0x43, 0xb8, 0x08, 0xf4, 0x2b, 0xb9, 0x1f, 0xf1, 0x06, 0x62, 0x3c, 0xeb, 0x44, 0x93, 0x07,
      0x10, 0xcb, 0xc8, 0x90, 0xea, 0x2f, 0x65, 0xa8, 0xc4, 0x07, 0x52, 0x67, 0x30, 0x74, 0xdb,
      0x20, 0x5d, 0x49, 0x99, 0x59, 0x62, 0xf6, 0xcc, 0x50, 0xcd, 0xac, 0xa7, 0xf0, 0x63, 0xc5,
      0xc2, 0xa4, 0x21, 0x9c, 0xbe, 0x17, 0x2f, 0xf9, 0x5e, 0x2e, 0xa8, 0x8a, 0x88, 0xa1, 0xab,
      0xa2, 0xea, 0x31, 0x9a, 0xef, 0xe2, 0xd6, 0xb0, 0x6f, 0xfd, 0xcd, 0x02, 0x89, 0x9f, 0x84,
      0x43, 0x1e, 0xc0, 0x5a, 0x0e, 0x95, 0x17, 0xd0, 0xac};
  constexpr uint8_t ack[] = {0x21, 0x31, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04,
                             0xd2, 0x00, 0x00, 0x02, 0xee, 0x94, 0x6d, 0xef, 0x3e, 0x16, 0x6e,
                             0x2c, 0xba, 0x12, 0x44, 0xdd, 0xdd, 0x38, 0x33, 0x0a, 0x9d, 0x92,
                             0x5b, 0x73, 0xb6, 0x01, 0x84, 0x46, 0x7c, 0xca, 0x3f, 0x84, 0x85,
                             0x4a, 0x72, 0xfe, 0x01, 0x3e, 0xf6, 0x16, 0x7b, 0x80, 0x52, 0xdb,
                             0x59, 0x51, 0x96, 0x61, 0xf5, 0x4c, 0x69, 0x64, 0x6a};
  Client c;
  assert(c.session.Begin(did, key, saved));
  memcpy(c.packet, request, sizeof(request));
  c.received = sizeof(request);
  assert(c.exchange() == Result::Authorized);
  assert(c.reply == sizeof(ack) && !memcmp(c.packet, ack, sizeof(ack)));
  puts("PASS independent encrypted setup request and exact wire acknowledgement");
}

void Lifecycle() {
  Client c;
  c.encode();
  c.ignored();
  assert(!c.session.Begin(0, key, saved));
  assert(!c.session.Begin(did, {}, saved));
  assert(!c.session.Begin(did, key, invalid));
  c.ignored();
  auto other = key;
  other[0]++;
  assert(c.session.Begin(did, other, saved));
  c.ignored();
  assert(c.session.Begin(did, key, saved));
  c.session.End();
  c.ignored();
  assert(c.session.Begin(did, key, saved));
  c.encode(valid, now, did + 1);
  c.ignored();
  c.encode(valid, now - 31);
  c.ignored();
  c.encode(valid, now + 31);
  c.ignored();
  c.encode();
  c.packet[16] ^= 1;
  c.ignored();
  c.encode();
  assert(c.exchange(32) == Result::Ignore && !c.reply);
  --c.received;
  c.ignored();
  c.encode();
  c.ok(R"({"id":4,"result":["ok"]})");
  assert(c.output.account == 1 && c.output.region == saved && c.output.gmt_offset_seconds == 0);
  assert(c.output.wifi.ssid_size == 6 && c.output.wifi.password_size == 13);
  assert(!memcmp(c.output.wifi.ssid.data(), "e2e-ap", 6));
  assert(!memcmp(c.output.wifi.password.data(), "e2e-pass-0001", 13));
  c.output = {};
  c.encode();
  c.ignored();
  puts("PASS miIO setup requires a fresh session and consumes it on success");
}

void Contract() {
  Client c;
  assert(c.session.Begin(did, key, saved));
  for (auto method : {"miIO.config_router_safe", "miIO.handshake", "miIO.restore", "miIO.info",
                      "miIO.bind_stat", "user.bind_key", "matter.get_onboarding", "miIO.ota"}) {
    std::string request = valid;
    request.replace(request.find("miIO."), strlen("miIO.config_router"), method);
    c.encode(request);
    c.ignored();
  }
  for (auto fields :
       {R"("uid":0)", R"("uid":1.5)", R"("uid":9007199254740992)", R"("bind_key":"unused")",
        R"("uid":2,"uid":3)", R"("uid":3,"ssid":"again")", R"("uid":2,"country_domain":"xx")",
        R"("uid":2,"country_domain":"sg1")", R"("uid":2,"gmt_offset":1.1)",
        R"("uid":2,"gmt_offset":50401)", R"("uid":2,"tz":"invalid\u0000truncation")"}) {
    c.encode(std::string(
                 R"({"id":1,"method":"miIO.config_router","params":{"ssid":"test","passwd":"",)") +
             fields + "}}");
    c.ignored();
  }
  for (
      auto fields :
      {R"("ssid":"test")", R"("ssid":"test","passwd":"short")", R"("ssid":"test","passwd":null)",
       R"("ssid":"","passwd":"")", R"("ssid":"123456789012345678901234567890123","passwd":"")",
       R"("ssid":"test","passwd":"12345678901234567890123456789012345678901234567890123456789012345")"}) {
    c.encode(std::string(R"({"id":1,"method":"miIO.config_router","params":{"uid":1,)") + fields +
             "}}");
    c.ignored();
  }
  c.encode(
      R"({"id":2147483647,"method":"miIO.config_router","params":{"uid":4294967297,"ssid":"12345678901234567890123456789012","passwd":"","country_domain":"de","gmt_offset":7200,"wifi_config":{"cc":"US"},"bind_key":"ignored","tz":"Europe/Bucharest"}})");
  c.ok(R"({"id":2147483647,"result":["ok"]})");
  assert(c.output.wifi.ssid_size == 32 && !c.output.wifi.password_size);
  assert(c.output.account == 4294967297 && c.output.gmt_offset_seconds == 7200);
  wifi_broker::State state{};
  state.enrollment.lan_token.fill(123);
  state.enrollment.lan_token_present = true;
  auto before = state.enrollment.lan_token;
  assert(Apply(c.output, state) && state.enrollment.lan_token == before);
  assert(state.enrollment.account_uid == 4294967297 && state.enrollment.cloud_enabled);
  assert(state.enrollment.cloud_region == deployment_region::Cloud &&
         state.radio_country == deployment_region::Radio);
  assert(!state.enrollment.ble_registration_present);
  puts("PASS UID config_router alone creates the Wi-Fi offer, preserving the local LAN enrollment");
}
} // namespace
int main() {
  Interop();
  Lifecycle();
  Contract();
}
