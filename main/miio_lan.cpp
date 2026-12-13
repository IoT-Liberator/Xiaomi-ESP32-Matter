#include "miio_wire.h"
#include "storage_map.h"
#include "xiaomi_policy.h"
#include "xiaomi_rpc.h"
#include "xiaomi_services.h"
#ifdef MIOT_HOST_TEST
#include "tests/support/miio_platform.h"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>
#else
#include "xiaomi_enrollment.h"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <esp_app_desc.h>
#include <esp_log.h>
#include <esp_mac.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <lwip/sockets.h>
#include <new>
#include <nvs.h>

#endif

namespace {
#ifndef MIOT_HOST_TEST
std::atomic<bool> lan_started{false};
std::atomic<bool> lan_answered{false};
#endif
uint32_t seconds() { return (uint32_t)(esp_timer_get_time() / 1000000); }
struct Server {
  uint64_t did;
  uint64_t enrollment_epoch = 0;
  uint32_t epoch;
  uint8_t token[16];
  miio_replay_entry_t replay[MIIO_REPLAY_SLOTS]{};
  uint8_t last_mic[16]{};
  size_t last_length = 0;
  /* At its own length, kept until the next new request (Dormitor bench, fl3, 2026-12-09: the
   * server was 8,320 bytes in one block while the heap fell to a 64-byte block). */
  uint8_t *last_reply = nullptr;
  void forget_reply() {
    delete[] last_reply;
    last_reply = nullptr;
    last_length = 0;
  }
  ~Server() { forget_reply(); }
};
static_assert(sizeof(Server) <= 3 * 1024, "the LAN service's resident state must stay small");
/* One datagram's buffers, for that datagram only: wiped and freed when it is answered. */
struct Scratch {
  uint8_t packet[MIIO_PACKET_MAX + 1];
  char plain[MIIO_JSON_MAX + 1];
  ~Scratch() {
    volatile uint8_t *p = reinterpret_cast<volatile uint8_t *>(this);
    for (size_t i = 0; i < sizeof(*this); ++i)
      p[i] = 0;
  }
};
/* One for the whole start, polled by the xiaomi task (docs/SERVICE_LIFECYCLE.md, step 4). */
Server *server;
int socket_fd = -1;
uint32_t hello_epoch = 0;
unsigned hello_budget = 8;
void finish() {
  if (socket_fd >= 0)
    close(socket_fd);
  socket_fd = -1;
  if (server) {
#ifndef MIOT_HOST_TEST
    wifi_broker::Wipe(server->token, sizeof(server->token));
    wifi_broker::Wipe(server->replay, sizeof(server->replay));
#endif
    delete server;
    server = nullptr;
  }
#ifndef MIOT_HOST_TEST
  lan_started.store(false);
#endif
}
bool open_socket() {
  socket_fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  sockaddr_in local{};
  local.sin_family = AF_INET;
  local.sin_port = htons(54321);
  local.sin_addr.s_addr = htonl(INADDR_ANY);
  return socket_fd >= 0 && bind(socket_fd, (sockaddr *)&local, sizeof(local)) == 0;
}
/* The token of the enrollment now; false without one (nothing is answered). */
bool refresh() {
#ifndef MIOT_HOST_TEST
  XiaomiEnrollment::Snapshot snapshot;
  if (!xiaomi_enrollment().Read(snapshot) || !snapshot.data.lan_token_present) {
    wifi_broker::Wipe(server->token, sizeof(server->token));
    wifi_broker::Wipe(server->replay, sizeof(server->replay));
    server->forget_reply();
    server->enrollment_epoch = 0;
    return false;
  }
  if (snapshot.epoch != server->enrollment_epoch) {
    memcpy(server->token, snapshot.data.lan_token.data(), sizeof(server->token));
    wifi_broker::Wipe(server->replay, sizeof(server->replay));
    server->forget_reply();
    server->enrollment_epoch = snapshot.epoch;
    server->epoch = esp_random();
  }
  wifi_broker::Wipe(&snapshot, sizeof(snapshot));
#endif
  return true;
}
/* One datagram, if one is waiting. */
bool datagram() {
  uint8_t probe;
  if (recv(socket_fd, &probe, 1, MSG_PEEK | MSG_DONTWAIT) < 0)
    return false;
  Scratch *w = new (std::nothrow) Scratch;
  sockaddr_in peer{};
  socklen_t peer_size = sizeof(peer);
  if (!w) { // dropped: the client asks again
    (void)recvfrom(socket_fd, &probe, 1, MSG_DONTWAIT, (sockaddr *)&peer, &peer_size);
    return true;
  }
  struct Owner {
    Scratch *w;
    ~Owner() { delete w; }
  } owner{w};
  int n = recvfrom(socket_fd, w->packet, sizeof(w->packet), MSG_DONTWAIT, (sockaddr *)&peer,
                   &peer_size);
  if (n < 0)
    return false;
#ifndef MIOT_HOST_TEST
  XiaomiEnrollmentLease lease(server->enrollment_epoch);
  if (!lease)
    return true;
#endif
  uint32_t now = server->epoch + seconds();
  if (miio_hello(w->packet, n)) {
    // Every hello is answered, within a budget of eight a second for all peers: the answer is
    // no larger than the hello, and a client starting again at once (python-miio sends three
    // hellos in each process) must still find the unit.
    if (now != hello_epoch) {
      hello_epoch = now;
      hello_budget = 8;
    }
    if (hello_budget) {
      --hello_budget;
      miio_hello_reply(w->packet, server->did, now);
      sendto(socket_fd, w->packet, 32, 0, (sockaddr *)&peer, peer_size);
    }
    return true;
  }
  uint32_t stamp;
  if (!miio_decode(server->token, server->did, w->packet, n, &stamp, w->plain) ||
      !miio_timestamp_valid(now, stamp))
    return true;
  uint32_t id;
  if (!xiaomi_rpc_request_id(w->plain, &id))
    return true;
  uint8_t mic[16]; // the answer below overwrites the datagram
  memcpy(mic, w->packet + 16, sizeof(mic));
  miio_replay_result_t replay =
      miio_replay_admit(server->replay, peer.sin_addr.s_addr, id, now, mic);
  bool duplicate = replay == MIIO_REQUEST_DUPLICATE;
  if (duplicate && server->last_length && !memcmp(server->last_mic, mic, sizeof(mic))) {
    sendto(socket_fd, server->last_reply, server->last_length, 0, (sockaddr *)&peer, peer_size);
    return true;
  }
  // A datagram met before, other than the last one, is answered again if it only reads: two
  // clients started in the same second (python-miio's first request is miIO.info with id 1 and
  // the hello's stamp) send the same bytes.
  if (duplicate && xiaomi_rpc_request_reads_only(w->plain))
    duplicate = false;
  bool reply = true;
  if (duplicate || replay == MIIO_REQUEST_FULL) {
    snprintf(w->plain, sizeof(w->plain), "{\"id\":%u,\"error\":{\"code\":%d,\"message\":\"%s\"}}",
             (unsigned)id, duplicate ? -32001 : -32000,
             duplicate ? "Repeated request id; result cache expired"
                       : "Request replay window full; retry later");
  } else {
    char lan_peer[INET_ADDRSTRLEN];
    const char *origin = inet_ntop(AF_INET, &peer.sin_addr, lan_peer, sizeof(lan_peer));
    reply = xiaomi_rpc_dispatch(server->did, w->plain, w->plain, sizeof(w->plain), origin);
  }
  if (reply) {
    size_t length =
        miio_encode(server->token, server->did, server->epoch + seconds(), w->plain, w->packet);
    if (length) {
      sendto(socket_fd, w->packet, length, 0, (sockaddr *)&peer, peer_size);
#ifndef MIOT_HOST_TEST
      lan_answered.store(true);
#endif
      if (replay == MIIO_REQUEST_NEW) {
        server->forget_reply();
        server->last_reply = new (std::nothrow) uint8_t[length];
        if (server->last_reply) { // without memory a repeat is answered as expired
          memcpy(server->last_reply, w->packet, length);
          server->last_length = length;
          memcpy(server->last_mic, mic, sizeof(mic));
        }
      }
    }
  }
  return true;
}
} // namespace
#ifndef MIOT_HOST_TEST
extern "C" bool xiaomi_lan_serving() { return lan_started.load(); }
extern "C" bool xiaomi_lan_answered() { return lan_answered.load(); }
#endif
/* The xiaomi task's turn: up to four waiting datagrams. True when one was handled. */
extern "C" bool xiaomi_lan_poll() {
  bool any = false;
  if (!server || !refresh())
    return false;
  for (unsigned i = 0; i < 4 && datagram(); ++i)
    any = true;
  return any;
}
extern "C" void xiaomi_lan_stop() { finish(); }
extern "C" bool xiaomi_lan_start() {
#ifndef MIOT_HOST_TEST
  if (lan_started.exchange(true))
    return true;
  XiaomiEnrollment::Snapshot snapshot;
  if (!xiaomi_enrollment().Read(snapshot) || !snapshot.data.lan_token_present) {
    lan_started.store(false);
    return false;
  }
#endif
  nvs_handle_t identity;
  if (nvs_open_from_partition(storage_map_nvs_label(STORAGE_XIAOMI), "xiaomi", NVS_READONLY,
                              &identity) != ESP_OK) {
#ifndef MIOT_HOST_TEST
    lan_started.store(false);
    wifi_broker::Wipe(&snapshot, sizeof(snapshot));
#endif
    ESP_LOGI("miio", "No private per-device Xiaomi identity; LAN disabled");
    return false;
  }
  server = new (std::nothrow) Server{};
  if (!server) {
    nvs_close(identity);
#ifndef MIOT_HOST_TEST
    lan_started.store(false);
    wifi_broker::Wipe(&snapshot, sizeof(snapshot));
#endif
    return false;
  }
  server->epoch = esp_random();
  uint8_t expected_mac[6], actual_mac[6];
  size_t mac_size = sizeof(expected_mac);
  esp_read_mac(actual_mac, ESP_MAC_WIFI_STA);
#ifdef MIOT_HOST_TEST
  size_t size = sizeof(server->token);
#else
  memcpy(server->token, snapshot.data.lan_token.data(), sizeof(server->token));
  server->enrollment_epoch = snapshot.epoch;
  wifi_broker::Wipe(&snapshot, sizeof(snapshot));
#endif
  bool ok = nvs_get_u64(identity, "did", &server->did) == ESP_OK && server->did != 0 &&
#ifdef MIOT_HOST_TEST
            nvs_get_blob(identity, "lan_token", server->token, &size) == ESP_OK && size == 16 &&
#endif
            nvs_get_blob(identity, "mac", expected_mac, &mac_size) == ESP_OK && mac_size == 6 &&
            !memcmp(expected_mac, actual_mac, 6);
  nvs_close(identity);
  unsigned nonzero = 0, not_ff = 0;
  for (uint8_t byte : server->token) {
    nonzero |= byte;
    not_ff |= byte ^ 0xff;
  }
  if (!ok || !nonzero || !not_ff || !open_socket()) {
    finish(); // closes the socket, wipes and frees the server, shows the service stopped
    return false;
  }
  hello_epoch = 0;
  hello_budget = 8;
  return true;
}
