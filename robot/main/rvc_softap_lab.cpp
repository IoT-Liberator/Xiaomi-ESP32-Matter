// esp-emu fixture only. No listener or real phone. Even the authorized
// offer below originates entirely in this fixture, never from the peer.
#include "rvc_console.h"
#include "rvc_softap_radio.h"
#include <cstring>

namespace rvc_softap {
namespace {
bool joined, addressed, submitted;
} // namespace

bool Settings(wifi_ap_config_t &ap) {
  constexpr char ssid[] = "MJSTG1-esp-emu";
  memcpy(ap.ssid, ssid, sizeof(ssid));
  ap.ssid_len = sizeof(ssid) - 1;
  ap.channel = 1;
  ap.authmode = WIFI_AUTH_OPEN;
  ap.max_connection = 1;
  ap.beacon_interval = 100;
  return true;
}

void Open(esp_netif_t *) { RVC_LOG(I, "RVC-LAB ap_started"); }
void Close() {
  joined = addressed = false;
  RVC_LOG(I, "RVC-LAB ap_stopped");
}
void Peer(bool connected) {
  joined = connected;
  addressed = false;
  if (joined)
    RVC_LOG(I, "RVC-LAB peer_joined");
}
void Addressed() {
  if (joined) {
    addressed = true;
    RVC_LOG(I, "RVC-LAB peer_addressed");
  }
}

bool Take(Offer &offer) {
  if (!joined || !addressed || submitted)
    return false;
  submitted = true; // One attempt per boot, even if a failure reopens the AP.
  constexpr char network[] = "e2e-ap";
  constexpr char pass[] = "e2e-pass-0001"; // Public esp-emu test network.
  auto &wifi = offer.wifi;
  wifi.ssid_size = sizeof(network) - 1;
  wifi.password_size = sizeof(pass) - 1;
  memcpy(wifi.ssid.data(), network, wifi.ssid_size);
  memcpy(wifi.password.data(), pass, wifi.password_size);
  offer.account = 1;
  offer.region = deployment_region::Cloud;
  offer.gmt_offset_seconds = 7200;
  return true;
}

void Report(Outcome outcome) {
  switch (outcome) {
  case Outcome::Refused:
    RVC_LOG(W, "RVC-LAB refused");
    break;
  case Outcome::Staged:
    RVC_LOG(I, "RVC-LAB candidate_staged");
    break;
  case Outcome::RolledBack:
    RVC_LOG(W, "RVC-LAB reverted");
    break;
  case Outcome::Committed:
    RVC_LOG(I, "RVC-LAB station_committed");
    break;
  }
}
} // namespace rvc_softap
