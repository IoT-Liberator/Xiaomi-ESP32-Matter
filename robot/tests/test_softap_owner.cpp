// Host-only OWNER provider. All identities, packets, clocks and radio events
// are invented here. No sockets, hardware, local configuration or accounts.
#include "miio_wire.h"
#include "rvc_softap_owner.h"
#include "rvc_softap_udp.h"
#include "xiaomi_enrollment.h"
#include "xiaomi_identity.h"
#include <arpa/inet.h>
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <esp_app_desc.h>
#include <esp_random.h>
#include <esp_timer.h>

namespace {
using namespace rvc_softap;
using provider::Result;

constexpr uint64_t did = 1234;
constexpr uint8_t station[] = {2, 0, 0, 0, 0, 7};
constexpr provider::Endpoint peer{0xc0000201, 12345}; // TEST-NET-1
constexpr int64_t second = 1000000, duration = 1800 * second;
constexpr char config[] =
    R"({"id":4,"method":"miIO.config_router","params":{"uid":1,"ssid":"unit","passwd":"lab-only"}})";
int64_t clock_us = 100 * second;
bool identity = true, lease = true;
int stations = 1;
uint32_t address = peer.ipv4;
esp_netif_t ap;
wifi_config_t radio;
std::array<uint8_t, 16> synthetic_rng{};

void Publish(wifi_broker::Enrollment enrollment = {}) {
  enrollment.cloud_region = {'s', 'g'};
  enrollment.lan_token_present = true;
  enrollment.lan_token.fill(0x42);
  assert(xiaomi_enrollment().Pause() && xiaomi_enrollment().Publish(enrollment));
}

void Open() {
  owner::Clear(); // Simulate broker initialization with an empty profile.
  assert(owner::Update(true) && owner::Active());
  assert(!owner::Update(true) && owner::Active());
  uint16_t port = 0;
  memset(radio.ap.password, 1, sizeof(radio.ap.password));
  assert(provider::Settings(radio.ap, port) && port == 54321);
  const auto &settings = radio.ap;
  assert(settings.authmode == WIFI_AUTH_OPEN && settings.max_connection == 1);
  for (auto byte : settings.password)
    assert(byte == 0);
  constexpr char name[] = "mijia-vacuum-v2_mibtABCD";
  assert(settings.ssid_len == sizeof(name) - 1 && !memcmp(settings.ssid, name, sizeof(name) - 1));
}

struct Packet {
  uint8_t bytes[MIIO_PACKET_MAX]{};
  size_t size = 32;
  explicit Packet(const char *json = nullptr) {
    if (json) {
      size = miio_encode(synthetic_rng.data(), did, clock_us / second, json, bytes);
      assert(size);
    } else {
      miio_hello_reply(bytes, UINT64_MAX, UINT32_MAX);
      assert(miio_hello(bytes, size));
    }
  }
};

// Pass by value so that a consumed request can be checked again unchanged.
Offer Check(Packet packet, Result expected, const char *response = nullptr,
            provider::Endpoint source = peer) {
  Offer offer{};
  size_t reply = 123;
  auto result =
      provider::Exchange(source, packet.bytes, packet.size, sizeof(packet.bytes), reply, offer);
  assert(result == expected);
  if (result != Result::Authorized)
    assert(!offer.account && !offer.wifi.ssid_size && !offer.wifi.password_size);
  if (result == Result::Ignore) {
    assert(!reply);
  } else if (response) {
    uint32_t stamp;
    char data[MIIO_JSON_MAX + 1];
    assert(miio_decode(synthetic_rng.data(), did, packet.bytes, reply, &stamp, data));
    assert(stamp == clock_us / second && !strcmp(data, response));
  } else {
    assert(reply == 32 && !memcmp(packet.bytes + 16, synthetic_rng.data(), synthetic_rng.size()));
  }
  return offer;
}

void Admission() {
  uint16_t port = 0;
  assert(!owner::Active() && !provider::Settings(radio.ap, port));
  assert(!owner::Update(false) && !owner::Active());
  assert(!owner::Update(true)); // No published enrollment.
  Publish();
  identity = false;
  assert(!owner::Update(true) && !owner::Active());
  identity = true;
  wifi_broker::Enrollment bound;
  bound.account_uid = 1;
  Publish(bound);
  assert(!owner::Update(true));
  bound.account_uid = 0;
  bound.ble_registration_present = true;
  bound.ble_registration.fill(7);
  Publish(bound);
  assert(!owner::Update(true));
  Publish();
  Open();
  assert(owner::Update(false) && !owner::Active());
  assert(!owner::Update(true) && !owner::Active() && !provider::Settings(radio.ap, port));
  puts("PASS OWNER automatic open AP only for an eligible empty profile with identity");
}

void Association() {
  Open();
  Check(Packet(), Result::Ignore);
  const auto saved = radio;
  for (int bad = 0; bad != 4; ++bad) {
    if (!bad)
      radio.ap.authmode = WIFI_AUTH_WPA2_PSK;
    else if (bad == 1)
      radio.ap.max_connection = 2;
    else if (bad == 2)
      --radio.ap.ssid_len;
    else
      ++radio.ap.ssid[0];
    provider::Joined();
    Check(Packet(), Result::Ignore);
    radio = saved;
  }
  provider::Joined();
  for (int count : {0, 2}) {
    stations = count;
    Check(Packet(), Result::Ignore);
  }
  stations = 1;
  lease = false;
  Check(Packet(), Result::Ignore);
  lease = true;
  Check(Packet(), Result::Ignore, nullptr, {peer.ipv4 + 1, peer.port});
  Check(Packet(), Result::Reply);
  const auto first = synthetic_rng;
  Check(Packet(), Result::Reply);
  assert(first == synthetic_rng);
  address = peer.ipv4 + 1;
  Check(Packet(), Result::Ignore);
  Check(Packet(), Result::Ignore, nullptr, {address, peer.port});
  address = peer.ipv4;
  provider::Left();
  Check(Packet(), Result::Ignore);
  owner::Clear();
  puts("PASS OWNER matching open AP, SSID, one station, matching DHCP lease and peer");
}

void Expiry() {
  Open();
  provider::Joined();
  Check(Packet(), Result::Reply);
  provider::Left();
  clock_us += duration - second;
  provider::Joined();
  Check(Packet(), Result::Reply);
  const Packet offer(config);
  clock_us += second;
  Check(offer, Result::Ignore);
  assert(!owner::Active() && owner::Update(true) && !owner::Update(true));
  assert(!owner::Active());
  puts("PASS OWNER rejoining does not extend or reopen the expired window");
}

void ConfigureRouter() {
  clock_us = 2000 * second;
  Open();
  provider::Joined();
  Check(Packet(), Result::Reply);
  // A complete response comparison also rejects extra fields or identifiers.
  Check(
      Packet(R"({"id":2,"method":"miIO.info","params":[]})"), Result::Reply,
      R"({"id":2,"result":{"model":"mijia.vacuum.v2","fw_ver":"1.2.3","hw_ver":"esp32","life":2000}})");
  Check(
      Packet(
          R"({"id":3,"method":"miIO.config_router","params":{"uid":0,"ssid":"unit","passwd":""}})"),
      Result::Ignore);
  const Packet request(config);
  constexpr char ack[] = R"({"id":4,"result":["ok"]})";
  auto offer = Check(request, Result::Authorized, ack);
  assert(offer.account == 1 && offer.region == deployment_region::Code({'s', 'g'}));
  assert(offer.wifi.ssid_size == 4 && !memcmp(offer.wifi.ssid.data(), "unit", 4));
  assert(offer.wifi.password_size == 8 && !memcmp(offer.wifi.password.data(), "lab-only", 8));
  Check(request, Result::Ignore);
  provider::Report(Outcome::Refused);
  assert(owner::Active());
  Check(Packet(), Result::Ignore);
  provider::Joined();
  Check(Packet(), Result::Reply);
  Check(request, Result::Ignore);
  Check(Packet(config), Result::Authorized, ack);
  provider::Report(Outcome::Staged);
  provider::Left();
  provider::Report(Outcome::RolledBack);
  assert(owner::Active());
  provider::Joined();
  Check(Packet(), Result::Reply);
  Check(request, Result::Ignore);
  Check(Packet(config), Result::Authorized, ack);
  provider::Report(Outcome::Staged);
  provider::Left();
  provider::Report(Outcome::Committed);
  assert(!owner::Active());
  provider::Joined();
  Check(Packet(), Result::Ignore);
  puts("PASS OWNER public info, invalid offer, single-use setup, refusal, rollback and commit");
}
} // namespace

extern "C" bool xiaomi_identity_did(uint64_t *value) {
  *value = did;
  return identity;
}
extern "C" bool xiaomi_identity_mac(uint8_t mac[6]) {
  const uint8_t device[] = {2, 0, 0, 0, 0xab, 0xcd};
  memcpy(mac, device, sizeof(device));
  return identity;
}
const esp_app_desc_t *esp_app_get_description() {
  static const esp_app_desc_t desc{"1.2.3"};
  return &desc;
}
int64_t esp_timer_get_time() { return clock_us; }
void esp_fill_random(void *dst, size_t length) {
  assert(length == synthetic_rng.size());
  synthetic_rng.fill(synthetic_rng[0] + 1);
  memcpy(dst, synthetic_rng.data(), length);
}
int esp_wifi_get_config(wifi_interface_t iface, wifi_config_t *out) {
  assert(iface == WIFI_IF_AP);
  *out = radio;
  return ESP_OK;
}
int esp_wifi_ap_get_sta_list(wifi_sta_list_t *list) {
  list->num = stations;
  memcpy(list->sta[0].mac, station, sizeof(station));
  return ESP_OK;
}
esp_netif_t *esp_netif_get_handle_from_ifkey(const char *key) {
  assert(!strcmp(key, "WIFI_AP_DEF"));
  return &ap;
}
int esp_netif_dhcps_get_clients_by_mac(esp_netif_t *iface, int count,
                                       esp_netif_pair_mac_ip_t *leases) {
  assert(iface == &ap && count == 1 && !memcmp(leases->mac, station, sizeof(station)));
  leases->ip.addr = htonl(address);
  return lease ? ESP_OK : -1;
}

int main() {
  Admission();
  Association();
  Expiry();
  ConfigureRouter();
}
