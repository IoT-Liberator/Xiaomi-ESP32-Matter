// Isolated esp-emu fixture only. No account or factory data and no outside peer.
#include "miio_wire.h"
#include "rvc_console.h"
#include "rvc_softap_miio.h"
#include <esp_random.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <lwip/sockets.h>

#include <array>
#include <cstring>
#include <new>

namespace rvc_softap::provider {
namespace {
constexpr uint64_t kTestDid = 0x7f00008;
constexpr uint16_t kServer = 56281;
constexpr uint16_t kClient = 56282;
constexpr uint32_t kTick = 750;
constexpr char kAp[] = "SESSION-EMU-ONLY";
constexpr char kFixture[] =
    R"({"id":1,"method":"miIO.config_router","params":{"ssid":"e2e-ap","passwd":"e2e-pass-0001","uid":1}})";
constexpr uint8_t kStart = 0x71;
constexpr uint8_t kStarted = 0x72;
miio::Session session;
std::array<uint8_t, 16> key{};
bool started;
bool attempted;

struct Probe {
  std::array<uint8_t, 16> setup{};
  uint8_t packet[MIIO_PACKET_MAX]{};
  char plain[MIIO_JSON_MAX + 1]{};
};

bool current_ap(esp_netif_t *&ap, esp_netif_ip_info_t &info) {
  ap = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
  return ap && esp_netif_get_ip_info(ap, &info) == ESP_OK && info.ip.addr;
}

int transact(int sock, const sockaddr_in &destination, uint8_t *buffer, size_t count) {
  if (sendto(sock, buffer, count, MSG_DONTWAIT, reinterpret_cast<const sockaddr *>(&destination),
             sizeof(destination)) != static_cast<ssize_t>(count))
    return -1;
  for (int i = 0; i < 60; ++i) {
    vTaskDelay(pdMS_TO_TICKS(50));
    sockaddr_in peer{};
    socklen_t address_size = sizeof(peer);
    auto n = recvfrom(sock, buffer, MIIO_PACKET_MAX, MSG_DONTWAIT,
                      reinterpret_cast<sockaddr *>(&peer), &address_size);
    if (n < 0)
      continue;
    if (peer.sin_family == AF_INET && peer.sin_port == destination.sin_port &&
        peer.sin_addr.s_addr == destination.sin_addr.s_addr)
      return static_cast<int>(n);
    return -1;
  }
  return -1;
}

bool try_exchange(int sock, Probe &probe) {
  esp_netif_t *ap = nullptr;
  esp_netif_ip_info_t info{};
  ifreq device{};
  if (!current_ap(ap, info) || esp_netif_get_netif_impl_name(ap, device.ifr_name) != ESP_OK ||
      !device.ifr_name[0] ||
      setsockopt(sock, SOL_SOCKET, SO_BINDTODEVICE, &device, sizeof(device)) != 0)
    return false;
  sockaddr_in local{};
  local.sin_family = AF_INET;
  local.sin_addr.s_addr = info.ip.addr;
  local.sin_port = htons(kClient);
  if (bind(sock, reinterpret_cast<sockaddr *>(&local), sizeof(local)) != 0)
    return false;
  RVC_LOG(I, "SESSION-LAB bound");
  sockaddr_in target = local;
  target.sin_port = htons(kServer);
  // One local rendezvous. The provider can receive only after the DHCP event.
  probe.packet[0] = kStart;
  if (transact(sock, target, probe.packet, 1) != 1 || probe.packet[0] != kStarted)
    return false;
  const auto size = miio_encode(probe.setup.data(), kTestDid, kTick, kFixture, probe.packet);
  if (!size)
    return false;
  RVC_LOG(I, "SESSION-LAB encoded");
  const auto n = transact(sock, target, probe.packet, size);
  if (n <= 0)
    return false;
  RVC_LOG(I, "SESSION-LAB received");
  uint32_t stamp = 0;
  if (!miio_decode(probe.setup.data(), kTestDid, probe.packet, n, &stamp, probe.plain) ||
      stamp != kTick)
    return false;
  return !strcmp(probe.plain, R"({"id":1,"result":["ok"]})");
}

void loop_task(void *ctx) {
  auto *probe = static_cast<Probe *>(ctx);
  vTaskDelay(pdMS_TO_TICKS(3000));
  int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (sock >= 0 && try_exchange(sock, *probe)) {
    RVC_LOG(I, "SESSION-LAB ack");
  } else {
    RVC_LOG(W, "SESSION-LAB failure");
  }
  if (sock >= 0)
    close(sock);
  wifi_broker::Wipe(probe, sizeof(*probe));
  delete probe;
  RVC_LOG(I, "SESSION-LAB client_stack=%u", (unsigned)uxTaskGetStackHighWaterMark(nullptr));
  vTaskDelete(nullptr);
}
} // namespace

bool Settings(wifi_ap_config_t &ap, uint16_t &port) {
  memcpy(ap.ssid, kAp, sizeof(kAp));
  ap.ssid_len = sizeof(kAp) - 1;
  ap.authmode = WIFI_AUTH_OPEN;
  ap.channel = 1;
  ap.beacon_interval = 100;
  ap.max_connection = 1;
  port = kServer;
  RVC_LOG(I, "SESSION-LAB settings");
  return true;
}

void Joined() {
  RVC_LOG(I, "SESSION-LAB joined");
  if (attempted)
    return;
  attempted = true;
  esp_fill_random(key.data(), key.size());
  auto *probe = new (std::nothrow) Probe;
  if (probe)
    probe->setup = key;
  if (!probe || xTaskCreate(loop_task, "session_probe", 4096, probe, 3, nullptr) != pdPASS) {
    if (probe) {
      wifi_broker::Wipe(probe, sizeof(*probe));
      delete probe;
    }
    wifi_broker::Wipe(key.data(), key.size());
    RVC_LOG(W, "SESSION-LAB failure");
  }
}

void Left() {
  session.End();
  started = false;
  wifi_broker::Wipe(key.data(), key.size());
  RVC_LOG(I, "SESSION-LAB left");
}

Result Exchange(const Endpoint &peer, uint8_t *packet, size_t received, size_t capacity,
                size_t &reply, Offer &verified) {
  reply = 0;
  esp_netif_t *ap = nullptr;
  esp_netif_ip_info_t info{};
  if (!current_ap(ap, info) || peer.ipv4 != ntohl(info.ip.addr) || peer.port != kClient)
    return Result::Ignore;
  if (!started) {
    if (received != 1 || capacity < 1 || packet[0] != kStart)
      return Result::Ignore;
    started = session.Begin(kTestDid, key, deployment_region::Cloud);
    wifi_broker::Wipe(key.data(), key.size());
    if (!started) {
      RVC_LOG(W, "SESSION-LAB failure");
      return Result::Ignore;
    }
    RVC_LOG(I, "SESSION-LAB begun");
    packet[0] = kStarted;
    reply = 1;
    return Result::Reply;
  }
  const auto result = session.Exchange(kTick, packet, received, capacity, reply, verified);
  if (result == Result::Authorized) {
    RVC_LOG(I, "SESSION-LAB authorized");
  } else {
    RVC_LOG(W, "SESSION-LAB declined");
  }
  RVC_LOG(I, "SESSION-LAB chip_stack=%u", (unsigned)uxTaskGetStackHighWaterMark(nullptr));
  return result;
}

void Report(Outcome outcome) {
  switch (outcome) {
  case Outcome::Refused:
    RVC_LOG(W, "SESSION-LAB refused");
    break;
  case Outcome::Staged:
    RVC_LOG(I, "SESSION-LAB staged");
    break;
  case Outcome::Committed:
    RVC_LOG(I, "SESSION-LAB committed");
    break;
  case Outcome::RolledBack:
    RVC_LOG(W, "SESSION-LAB reverted");
    break;
  }
}
} // namespace rvc_softap::provider
