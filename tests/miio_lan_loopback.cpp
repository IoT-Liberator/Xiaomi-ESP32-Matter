// A host-side stand-in for a unit's MIIO LAN service, for tools/matter-onboarding.py: the
// firmware's own wire codec (main/miio_wire.c), replay and timestamp rules (main/xiaomi_policy.c)
// and dispatcher (main/xiaomi_rpc.cpp), behind a UDP socket bound to the loopback address on a
// port the system picks. The receive loop repeats the steps of main/miio_lan.cpp in the same
// order; it is not that file, which needs the unit's network stack and enrollment record.
//
//   miio_lan_loopback <token: 32 hex digits> <device id> <fabrics, or "none" for no payload>
//
// `matter.reset_onboarding` is answered by the firmware's dispatcher; the restart that follows is
// played by switching to a second published example passcode at once. With ":stuck" after the
// number of fabrics, the record stays as it was, as on a unit whose start could not draw.
//
// It prints the port, serves until it receives the four bytes "quit" or for at most 60 seconds,
// and then prints how many requests reached the dispatcher.
// The onboarding values are the published example of the Matter SDK, never a unit's.
#include "wifi_broker_platform.h"
#include "matter_factory.h"
#include "miio_wire.h"
#include "support/miio_platform.h"
#include "xiaomi_policy.h"
#include "xiaomi_rpc.h"
#include <cstdio>
#include <cstdlib>
#include <ctime>

extern "C" {
uint32_t mcu_link_request_tracked(miot_operation_t, const miot_property_t *, size_t) { return 0; }
bool mcu_link_take_result(uint32_t, miot_tracked_result_t *) { return false; }
void mcu_link_abandon_result(uint32_t) {}
int32_t mcu_link_refusal(miot_operation_t, const miot_property_t *) { return -4003; }
bool mcu_link_get(uint16_t, uint16_t, miot_mb3_value_t *) { return false; }
bool xiaomi_ota_start(const char *, const char *, bool) { return false; }
bool xiaomi_xdumper_start(const char *, const char *) { return false; }
const char *xiaomi_ota_state() { return "idle"; }
unsigned xiaomi_ota_progress() { return 0; }
bool stm32_update_start(const char *, const char *, int, bool, bool, bool) { return false; }
void mcu_auto_keep(void) {}
const char *stm32_update_state() { return nullptr; }
unsigned stm32_update_progress() { return 0; }
int stm32_update_last_result() { return 0; }
int stm32_update_boot() { return 0; }
bool stm32_update_store_verify(int, uint32_t *, uint8_t *) { return false; }
}

static int fabrics = -1; // negative: a layout without a payload
static bool renewed, stuck;
extern "C" bool wifi_broker_forget_account() { return false; }
extern "C" wifi_broker_account_t wifi_broker_set_account(uint64_t, const char *, int32_t) {
  return WIFI_BROKER_ACCOUNT_BUSY;
}
extern "C" bool matter_factory_renew() {
  renewed = !stuck;
  return true;
}
extern "C" bool matter_factory_onboarding(matter_onboarding_t *out) {
  memset(out, 0, sizeof(*out));
  if (fabrics < 0)
    return false;
  const onboarding_fields_t fields = {0xFFF2,
                                      0x8001,
                                      0,
                                      ONBOARDING_DISCOVERY_BLE | ONBOARDING_DISCOVERY_ON_NETWORK,
                                      (uint16_t)(renewed ? 3841 : 3840),
                                      renewed ? 20202022u : 20202021u};
  out->discriminator = fields.discriminator;
  out->fabrics = (uint8_t)fabrics;
  return onboarding_qr(&fields, out->qr) && onboarding_manual(&fields, out->manual);
}

int main(int argc, char **argv) {
  uint8_t token[16];
  if (argc != 4 || strlen(argv[1]) != 32)
    return 2;
  for (unsigned i = 0; i < 16; ++i) {
    unsigned byte;
    if (sscanf(argv[1] + 2 * i, "%2x", &byte) != 1)
      return 2;
    token[i] = (uint8_t)byte;
  }
  uint64_t did = strtoull(argv[2], nullptr, 10);
  fabrics = strcmp(argv[3], "none") ? atoi(argv[3]) : -1;
  stuck = strstr(argv[3], ":stuck") != nullptr;
  int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  sockaddr_in local{};
  local.sin_family = AF_INET;
  local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  socklen_t size = sizeof(local);
  if (fd < 0 || bind(fd, (sockaddr *)&local, sizeof(local)) != 0 ||
      getsockname(fd, (sockaddr *)&local, &size) != 0)
    return 1;
  printf("%u\n", (unsigned)ntohs(local.sin_port));
  fflush(stdout);
  timeval timeout{1, 0};
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
  static miio_replay_entry_t replay[MIIO_REPLAY_SLOTS];
  static uint8_t packet[MIIO_PACKET_MAX + 1], last_reply[MIIO_PACKET_MAX];
  static char plain[MIIO_JSON_MAX + 1];
  uint8_t last_mic[16] = {};
  size_t last_length = 0;
  unsigned dispatched = 0;
  const uint32_t epoch = 1000000;
  time_t started = time(nullptr);
  while (time(nullptr) - started < 60) {
    sockaddr_in peer{};
    socklen_t peer_size = sizeof(peer);
    ssize_t n = recvfrom(fd, packet, sizeof(packet), 0, (sockaddr *)&peer, &peer_size);
    if (n < 0)
      continue;
    if (n == 4 && !memcmp(packet, "quit", 4)) // the test is done: report and leave
      break;
    uint32_t now = epoch + (uint32_t)(time(nullptr) - started);
    if (miio_hello(packet, (size_t)n)) {
      miio_hello_reply(packet, did, now);
      sendto(fd, packet, 32, 0, (sockaddr *)&peer, peer_size);
      continue;
    }
    uint32_t stamp, id;
    if (!miio_decode(token, did, packet, (size_t)n, &stamp, plain) ||
        !miio_timestamp_valid(now, stamp) || !xiaomi_rpc_request_id(plain, &id))
      continue;
    uint8_t mic[16];
    memcpy(mic, packet + 16, sizeof(mic));
    miio_replay_result_t admitted = miio_replay_admit(replay, peer.sin_addr.s_addr, id, now, mic);
    bool duplicate = admitted == MIIO_REQUEST_DUPLICATE;
    if (duplicate && last_length && !memcmp(last_mic, mic, sizeof(mic))) {
      sendto(fd, last_reply, last_length, 0, (sockaddr *)&peer, peer_size);
      continue;
    }
    // A datagram met before, other than the last one, is answered again if it only reads: two
    // clients started in the same second (python-miio's first request is miIO.info with id 1 and
    // the hello's stamp) send the same bytes.
    if (duplicate && xiaomi_rpc_request_reads_only(plain))
      duplicate = false;
    bool reply = true;
    if (duplicate || admitted == MIIO_REQUEST_FULL) {
      snprintf(plain, sizeof(plain), "{\"id\":%u,\"error\":{\"code\":%d,\"message\":\"%s\"}}",
               (unsigned)id, duplicate ? -32001 : -32000,
               duplicate ? "Repeated request id; result cache expired"
                         : "Request replay window full; retry later");
    } else {
      ++dispatched;
      reply = xiaomi_rpc_dispatch(did, plain, plain, sizeof(plain), "127.0.0.1");
    }
    if (!reply)
      continue;
    size_t length = miio_encode(token, did, now, plain, packet);
    if (!length)
      continue;
    sendto(fd, packet, length, 0, (sockaddr *)&peer, peer_size);
    if (admitted == MIIO_REQUEST_NEW) {
      memcpy(last_reply, packet, length);
      last_length = length;
      memcpy(last_mic, mic, sizeof(mic));
    }
  }
  printf("dispatched %u\n", dispatched);
  return 0;
}
