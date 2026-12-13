// Device-side Xiaomi Home setup on the original MJSTG1 Wi-Fi board.
// The factory identity supplies the AP name. The LAN service stays separate.
#include "rvc_softap_owner.h"
#include "miio_wire.h"
#include "miot_product.h"
#include "rvc_softap_miio.h"
#include "xiaomi_enrollment.h"
#include "xiaomi_identity.h"
#include "xiaomi_policy.h"
#include <array>
#include <cstring>
#include <esp_random.h>
#include <esp_timer.h>
#ifdef MIOT_HOST_TEST
#include <arpa/inet.h>
#define SETUP_EVENT(message) ((void)0)
#else
#include "rvc_console.h"
#include <lwip/inet.h>
#define SETUP_EVENT(message) RVC_LOG(I, "SoftAP " message)
#endif

namespace {
using Bytes = std::array<uint8_t, 16>;
using wifi_broker::Wipe;

// All state belongs exclusively to the CHIP task.
bool finished;
struct Window {
  uint64_t did = 0;
  deployment_region::Code region{};
  char name[33]{};
  int64_t until = 0;
} window;

struct Association {
  Bytes setup{};
  bool joined = false;
  uint32_t peer = 0;
} association;
rvc_softap::miio::Session session;

// Documented lifetime of the Xiaomi AP setup window. Neither reconnects
// nor rejected packets extend the interval.
constexpr int64_t duration = 30LL * 60 * 1000000;

void forget_peer() {
  session.End();
  Wipe(&association, sizeof(association));
}

bool identify() {
  uint8_t mac[6]{};
  XiaomiEnrollment::Snapshot profile{};
  const bool valid = xiaomi_identity_did(&window.did) && window.did && xiaomi_identity_mac(mac) &&
                     xiaomi_hostname(MIOT_PRODUCT_MODEL, mac, window.name, sizeof(window.name)) &&
                     xiaomi_enrollment().Read(profile) && !profile.data.account_uid &&
                     !profile.data.ble_registration_present &&
                     deployment_region::Find(profile.data.cloud_region);
  if (valid)
    window.region = profile.data.cloud_region;
  Wipe(&profile, sizeof(profile));
  return valid;
}

// The AP is configured for one station. Match the datagram to the leased
// address of that station, including on an interface change or rejoin.
bool authorized_station(uint32_t address) {
  auto *ap = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
  wifi_sta_list_t clients{};
  if (!ap || !address || esp_wifi_ap_get_sta_list(&clients) != ESP_OK || clients.num != 1)
    return false;
  esp_netif_pair_mac_ip_t lease{};
  memcpy(lease.mac, clients.sta[0].mac, sizeof(lease.mac));
  return esp_netif_dhcps_get_clients_by_mac(ap, 1, &lease) == ESP_OK &&
         ntohl(lease.ip.addr) == address;
}
} // namespace

namespace rvc_softap::owner {
void Clear() {
  finished = false;
  Wipe(&window, sizeof(window));
  forget_peer();
}

bool Active() { return window.until && esp_timer_get_time() < window.until; }

bool Update(bool eligible) {
  if (window.until) {
    if (eligible && Active())
      return false;
    Clear();
    // Closing a window must not immediately open another on the next tick.
    finished = true;
    SETUP_EVENT("closed");
    return true;
  }
  if (!eligible || finished || !identify())
    return false;
  window.until = esp_timer_get_time() + duration;
  SETUP_EVENT("owner accepted");
  return true;
}
} // namespace rvc_softap::owner

namespace rvc_softap::provider {
bool Settings(wifi_ap_config_t &ap, uint16_t &port) {
  if (!owner::Active())
    return false;
  ap = {};
  ap.ssid_len = static_cast<uint8_t>(strlen(window.name));
  memcpy(ap.ssid, window.name, ap.ssid_len);
  ap.authmode = WIFI_AUTH_OPEN;
  ap.channel = 1;
  ap.max_connection = 1;
  ap.beacon_interval = 100;
  port = 54321;
  SETUP_EVENT("open configured");
  return true;
}

void Joined() {
  forget_peer();
  if (!owner::Active())
    return;
  wifi_config_t cfg{};
  association.joined = esp_wifi_get_config(WIFI_IF_AP, &cfg) == ESP_OK &&
                       cfg.ap.authmode == WIFI_AUTH_OPEN && cfg.ap.max_connection == 1 &&
                       cfg.ap.ssid_len == strlen(window.name) &&
                       !memcmp(cfg.ap.ssid, window.name, cfg.ap.ssid_len);
  Wipe(&cfg, sizeof(cfg));
  if (association.joined)
    SETUP_EVENT("station joined");
}

void Left() { forget_peer(); }

Result Exchange(const Endpoint &peer, uint8_t *packet, size_t received, size_t capacity,
                size_t &reply, Offer &verified) {
  reply = 0;
  if (!association.joined || !owner::Active() || !packet || received > capacity ||
      capacity < MIIO_PACKET_MAX || !authorized_station(peer.ipv4) ||
      (association.peer && peer.ipv4 != association.peer))
    return Result::Ignore;

  const uint32_t now = static_cast<uint32_t>(esp_timer_get_time() / 1000000);
  if (miio_hello(packet, received)) {
    if (!association.peer) {
      // The setup session is local to this AP association. Its material is
      // fresh on every association and has no rights on the LAN or Cloud.
      esp_fill_random(association.setup.data(), association.setup.size());
      if (!session.Begin(window.did, association.setup, window.region)) {
        forget_peer();
        return Result::Ignore;
      }
      association.peer = peer.ipv4;
      SETUP_EVENT("setup session");
    }
    miio_hello_reply(packet, window.did, now);
    memcpy(packet + 16, association.setup.data(), association.setup.size());
    reply = 32;
    return Result::Reply;
  }
  if (!association.peer)
    return Result::Ignore;
  auto result = session.Exchange(now, packet, received, capacity, reply, verified);
  if (result == Result::Authorized) {
    forget_peer();
    SETUP_EVENT("router accepted");
  } else if (result == Result::Reply) {
    SETUP_EVENT("device info");
  } else {
    SETUP_EVENT("request ignored");
  }
  return result;
}

void Report(Outcome outcome) {
  switch (outcome) {
  case Outcome::Staged:
    SETUP_EVENT("staged");
    break;
  case Outcome::Committed:
    owner::Clear();
    SETUP_EVENT("committed");
    break;
  case Outcome::RolledBack:
    SETUP_EVENT("rolled back");
    break;
  case Outcome::Refused:
    forget_peer();
    SETUP_EVENT("refused");
    break;
  }
}
} // namespace rvc_softap::provider
