// The real radio event adapter and UDP reader run on loopback. The one-byte
// commands below are private to this test. They implement no phone protocol.
#include "miio_wire.h"
#include "rvc_softap_udp.h"
#include <arpa/inet.h>
#include <cassert>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

namespace {
using namespace rvc_softap;
esp_netif_t ap;
wifi_mode_t mode;
bool joined;
unsigned calls, departures, refused;
sockaddr_in local{}, remote{};
int client;

// Let the OS choose distinct loopback ports for the AP and the peer.
int Bind(sockaddr_in &address) {
  int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  assert(fd >= 0);
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  assert(bind(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == 0);
  socklen_t len = sizeof(address);
  assert(getsockname(fd, reinterpret_cast<sockaddr *>(&address), &len) == 0);
  return fd;
}

void NoListener() {
  int probe = Bind(local); // Fails if the AP still owns this port.
  close(probe);
  Offer offer;
  assert(!Take(offer));
}

void Send(uint8_t kind, size_t length = 1) {
  uint8_t bytes[MIIO_PACKET_MAX + 32]{kind};
  assert(length <= sizeof(bytes));
  assert(sendto(client, bytes, length, 0, reinterpret_cast<sockaddr *>(&local), sizeof(local)) ==
         static_cast<ssize_t>(length));
}

// Delivery on loopback can be asynchronous. Drive the same nonblocking
// broker ticks as the device, without resending the datagram.
bool ExchangeTick(Offer &offer) {
  unsigned before = calls;
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
  while (calls == before) {
    if (Take(offer))
      return true;
    assert(std::chrono::steady_clock::now() < deadline);
    std::this_thread::yield();
  }
  return false;
}

void ExpectReply(int expected) {
  pollfd wait{client, POLLIN, 0};
  assert(poll(&wait, 1, expected ? 1000 : 0) == (expected ? 1 : 0));
  uint8_t answer[2]{};
  sockaddr_in from{};
  socklen_t len = sizeof(from);
  auto n = recvfrom(client, answer, sizeof(answer), MSG_DONTWAIT,
                    reinterpret_cast<sockaddr *>(&from), &len);
  if (!expected) {
    assert(n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
    return;
  }
  assert(n == 1 && answer[0] == expected);
  assert(from.sin_addr.s_addr == local.sin_addr.s_addr && from.sin_port == local.sin_port);
}
} // namespace

esp_netif_t *esp_netif_get_handle_from_ifkey(const char *key) {
  assert(!strcmp(key, "WIFI_AP_DEF"));
  return &ap;
}
esp_netif_t *esp_netif_create_default_wifi_ap() { return &ap; }
int esp_netif_get_ip_info(esp_netif_t *iface, esp_netif_ip_info_t *info) {
  assert(iface == &ap);
  info->ip.addr = htonl(INADDR_LOOPBACK);
  return ESP_OK;
}
int esp_wifi_set_mode(wifi_mode_t m) {
  mode = m;
  return ESP_OK;
}
int esp_wifi_set_config(wifi_interface_t iface, wifi_config_t *config) {
  assert(iface == WIFI_IF_AP && config->ap.ssid[0] == 'T' && config->ap.max_connection == 1);
  return ESP_OK;
}

namespace rvc_softap::provider {
bool Settings(wifi_ap_config_t &config, uint16_t &port) {
  config.ssid[0] = 'T';
  config.ssid_len = 1;
  port = ntohs(local.sin_port);
  return true;
}
void Joined() {
  assert(!joined);
  joined = true;
}
void Left() {
  assert(joined);
  joined = false;
  ++departures;
}
void Report(Outcome result) {
  assert(result == Outcome::Refused);
  ++refused;
}
Result Exchange(const Endpoint &peer, uint8_t *packet, size_t received, size_t capacity,
                size_t &reply, Offer &verified) {
  ++calls;
  assert(joined && peer.ipv4 == INADDR_LOOPBACK && peer.port == ntohs(remote.sin_port));
  assert(received && received <= capacity && capacity == MIIO_PACKET_MAX);
  assert(!verified.account && !reply);
  const wifi_broker::Wifi defaults{};
  assert(verified.wifi.minimum_rssi == defaults.minimum_rssi && verified.wifi.sort_by_signal &&
         verified.wifi.pmf_capable);
  const uint8_t kind = packet[0];
  packet[0] = kind == 'Q' ? '!' : kind;
  reply = 1;
  if (kind == 'Q')
    return Result::Reply;
  if (kind == 'N') {
    reply = 0;
    return Result::Reply;
  }
  if (kind == 'I')
    return Result::Ignore; // Ignore wins even when the provider filled a reply.
  assert(kind == 'A' || kind == 'X');
  verified.wifi.ssid_size = 1;
  verified.wifi.ssid[0] = 'F';
  verified.account = 1;
  verified.region = deployment_region::Cloud;
  if (kind == 'X')
    reply = capacity + 1;
  return Result::Authorized;
}
} // namespace rvc_softap::provider

int main() {
  using namespace rvc_softap;
  client = Bind(remote);
  int reserved = Bind(local);
  close(reserved);
  Offer offer;

  assert(Configure(false) && mode == WIFI_MODE_STA);
  WifiEvent(WIFI_EVENT_AP_START);
  WifiEvent(WIFI_EVENT_AP_STACONNECTED);
  IpEvent(IP_EVENT_ASSIGNED_IP_TO_CLIENT);
  assert(!joined);
  NoListener();
  assert(Configure(true) && mode == WIFI_MODE_APSTA);
  WifiEvent(WIFI_EVENT_AP_START);
  IpEvent(IP_EVENT_ASSIGNED_IP_TO_CLIENT);
  NoListener();
  WifiEvent(WIFI_EVENT_AP_STACONNECTED);
  assert(joined);
  NoListener();
  IpEvent(IP_EVENT_ASSIGNED_IP_TO_CLIENT);
  assert(!Take(offer) && !calls);
  Send('Q');
  assert(!ExchangeTick(offer) && calls == 1);
  ExpectReply('!');
  puts("PASS station has no listener, SoftAP requires join and DHCP, reply alone grants no offer");

  for (size_t size : {0, MIIO_PACKET_MAX + 1, MIIO_PACKET_MAX + 32}) {
    Send('A', size);
    assert(!Take(offer) && calls == 1);
    ExpectReply(0);
  }
  Send('Q', MIIO_PACKET_MAX);
  assert(!ExchangeTick(offer) && calls == 2);
  ExpectReply('!');
  for (auto kind : {'I', 'N', 'X'}) {
    Send(kind);
    assert(!ExchangeTick(offer) && !offer.account);
    ExpectReply(0);
  }
  assert(calls == 5 && refused == 1);
  puts("PASS empty, exact limit, oversized and truncated UDP, ignored, silent and oversized "
       "replies");

  Send('Q');
  Send('A'); // Leave an authorized request queued in the old socket.
  assert(!ExchangeTick(offer) && calls == 6);
  ExpectReply('!');
  WifiEvent(WIFI_EVENT_AP_STADISCONNECTED);
  assert(!joined && departures == 1);
  NoListener();
  WifiEvent(WIFI_EVENT_AP_STACONNECTED);
  IpEvent(IP_EVENT_ASSIGNED_IP_TO_CLIENT);
  Send('Q'); // The first exchange after reconnect must be this new request.
  assert(!ExchangeTick(offer) && calls == 7);
  ExpectReply('!');
  Send('A');
  assert(ExchangeTick(offer) && calls == 8);
  ExpectReply('A');
  wifi_broker::State candidate;
  assert(Apply(offer, candidate) && candidate.enrollment.account_uid == 1);
  assert(candidate.wifi.ssid_size == 1 && candidate.wifi.ssid[0] == 'F');
  assert(!Take(offer));
  WifiEvent(WIFI_EVENT_AP_STOP);
  assert(!joined && departures == 2);
  NoListener();
  puts("PASS stale datagram discarded across reconnect, one explicit synthetic offer, AP stop");

  // Applying an existing station profile also tears down a running listener.
  assert(Configure(true));
  WifiEvent(WIFI_EVENT_AP_START);
  WifiEvent(WIFI_EVENT_AP_STACONNECTED);
  IpEvent(IP_EVENT_ASSIGNED_IP_TO_CLIENT);
  Send('Q');
  assert(!ExchangeTick(offer));
  ExpectReply('!');
  assert(Configure(false) && mode == WIFI_MODE_STA && departures == 3);
  NoListener();

  // A bind failure does not mean that the connected phone has left.
  reserved = Bind(local);
  assert(Configure(true));
  WifiEvent(WIFI_EVENT_AP_START);
  WifiEvent(WIFI_EVENT_AP_STACONNECTED);
  IpEvent(IP_EVENT_ASSIGNED_IP_TO_CLIENT);
  assert(joined && departures == 3 && !Take(offer));
  close(reserved);
  IpEvent(IP_EVENT_ASSIGNED_IP_TO_CLIENT);
  Send('Q');
  assert(!ExchangeTick(offer));
  ExpectReply('!');
  WifiEvent(WIFI_EVENT_AP_STOP);
  assert(!joined && departures == 4);
  NoListener();
  puts("PASS DHCP after a failed bind retains the same association");
  close(client);
  puts("PASS station reconfiguration closes the active listener without an AP stop event");
}
