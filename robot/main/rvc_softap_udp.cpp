#include "rvc_softap_udp.h"
#include "miio_wire.h"
#include <memory>
#include <new>
#ifdef MIOT_HOST_TEST
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#else
#include "rvc_console.h"
#include <lwip/sockets.h>
#endif

namespace rvc_softap {
namespace {
esp_netif_t *interface;
uint16_t port;
bool joined;
int fd = -1;

// Allocate only for the lifetime of a phone's DHCP lease. One extra byte
// distinguishes an oversize datagram from an exactly full one on lwIP.
struct Packet {
  uint8_t data[MIIO_PACKET_MAX + 1]{};
  Offer offer{};
  void clear() {
    wifi_broker::Wipe(this, sizeof(*this));
    // The Wi-Fi policy has nonzero defaults for RSSI, sorting and PMF.
    offer = Offer{};
  }
};
std::unique_ptr<Packet> packet;

bool listen_ap(int sock) {
  esp_netif_ip_info_t info{};
  if (esp_netif_get_ip_info(interface, &info) != ESP_OK || !info.ip.addr)
    return false;
#ifndef MIOT_HOST_TEST
  ifreq device{};
  if (esp_netif_get_netif_impl_name(interface, device.ifr_name) != ESP_OK || !device.ifr_name[0] ||
      setsockopt(sock, SOL_SOCKET, SO_BINDTODEVICE, &device, sizeof(device)) != 0)
    return false;
#endif
  sockaddr_in local{};
  local.sin_family = AF_INET;
  local.sin_addr.s_addr = info.ip.addr;
  local.sin_port = htons(port);
  return bind(sock, reinterpret_cast<sockaddr *>(&local), sizeof(local)) == 0;
}

void close_socket() {
  if (fd >= 0)
    close(fd);
  fd = -1;
  packet.reset();
}

void disconnect() {
  close_socket();
  if (joined)
    provider::Left();
  joined = false;
}
} // namespace

bool Settings(wifi_ap_config_t &config) {
  port = 0;
  if (!provider::Settings(config, port) || !port || !config.ssid[0])
    return false;
  config.max_connection = 1;
  return true;
}

void Open(esp_netif_t *ap) { interface = ap; }
void Close() {
  disconnect();
  interface = nullptr;
}

void Peer(bool connected) {
  disconnect();
  if (connected && interface) {
    joined = true;
    provider::Joined();
  }
}

void Addressed() {
  if (!joined || fd >= 0)
    return;
  packet.reset(new (std::nothrow) Packet);
  fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (!packet || fd < 0 || !listen_ap(fd)) {
    close_socket();
#ifndef MIOT_HOST_TEST
    RVC_LOG(E, "SoftAP UDP unavailable");
#endif
    return;
  }
#ifndef MIOT_HOST_TEST
  RVC_LOG(I, "SoftAP UDP ready");
#endif
}

bool Take(Offer &verified) {
  if (fd < 0)
    return false;

  // One nonblocking receive per broker tick. An AP join or a DHCP event
  // merely opens the socket and can never create an enrollment.
  sockaddr_in from{};
  socklen_t address_size = sizeof(from);
  auto &slot = *packet;
  const auto size = recvfrom(fd, slot.data, sizeof(slot.data), MSG_DONTWAIT,
                             reinterpret_cast<sockaddr *>(&from), &address_size);
  if (size <= 0)
    return false;
  bool accepted = false;
  if (size <= MIIO_PACKET_MAX && from.sin_family == AF_INET) {
    const provider::Endpoint peer{ntohl(from.sin_addr.s_addr), ntohs(from.sin_port)};
    size_t reply = 0;
    const auto result =
        provider::Exchange(peer, slot.data, size, MIIO_PACKET_MAX, reply, slot.offer);
    if ((result == provider::Result::Reply || result == provider::Result::Authorized) &&
        reply <= MIIO_PACKET_MAX) {
      bool sent =
          !reply || sendto(fd, slot.data, reply, MSG_DONTWAIT, reinterpret_cast<sockaddr *>(&from),
                           address_size) == static_cast<ssize_t>(reply);
      if (sent && result == provider::Result::Authorized) {
        verified = slot.offer;
        accepted = true;
      }
    }
    if (result == provider::Result::Authorized && !accepted)
      provider::Report(Outcome::Refused);
  }
  slot.clear();
  return accepted;
}

void Report(Outcome result) { provider::Report(result); }
} // namespace rvc_softap
