/* The provisioning frames of main/xiaomi_ble_net.c: fields in one piece and in several, the
 * limits, the fixed-size fields and what applies or drops the candidate. */
#include "xiaomi_ble_net.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* One frame: [length, type, data]. */
static xiaomi_ble_net_action_t frame(xiaomi_ble_net_t *net, uint8_t length, uint8_t type,
                                     const void *data, size_t size) {
  uint8_t bytes[20];
  assert(size <= 18);
  bytes[0] = length;
  bytes[1] = type;
  memcpy(bytes + 2, data, size);
  return xiaomi_ble_net_frame(net, bytes, size + 2);
}

/* A text field as a phone sends it: pieces of 18 bytes, the last one with its own length. */
static xiaomi_ble_net_action_t text(xiaomi_ble_net_t *net, uint8_t type, const char *value) {
  size_t size = strlen(value), offset = 0;
  xiaomi_ble_net_action_t action = XIAOMI_BLE_NET_NOTHING;
  do {
    size_t piece = size - offset > 18 ? 18 : size - offset;
    uint8_t length = (uint8_t)(offset + piece == size ? piece : 0xff);
    action = frame(net, length, type, value + offset, piece);
    offset += piece;
  } while (offset < size);
  return action;
}

static void start(xiaomi_ble_net_t *net) {
  static const uint8_t account[8] = {0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01};
  xiaomi_ble_net_reset(net);
  assert(frame(net, 8, XIAOMI_BLE_NET_START, account, 8) == XIAOMI_BLE_NET_NOTHING);
  assert(net->active && net->candidate.account == 0x0102030405060708ull);
}

static void whole_setup(void) {
  xiaomi_ble_net_t net;
  static const uint8_t gmt[4] = {0x20, 0x1c, 0, 0}; /* 7200 */
  start(&net);
  assert(frame(&net, 4, XIAOMI_BLE_NET_GMT, gmt, 4) == XIAOMI_BLE_NET_NOTHING);
  assert(frame(&net, 3, XIAOMI_BLE_NET_REGION, "de", 3) == XIAOMI_BLE_NET_NOTHING);
  assert(frame(&net, 3, XIAOMI_BLE_NET_COUNTRY, "RO", 3) == XIAOMI_BLE_NET_NOTHING);
  assert(text(&net, XIAOMI_BLE_NET_TIMEZONE, "Europe/Bucharest") == XIAOMI_BLE_NET_NOTHING);
  assert(text(&net, XIAOMI_BLE_NET_CONFIG, "wifi") == XIAOMI_BLE_NET_NOTHING);
  assert(text(&net, XIAOMI_BLE_NET_BIND_KEY, "0123456789abcdef0123456789abcdef") ==
         XIAOMI_BLE_NET_NOTHING);
  assert(text(&net, XIAOMI_BLE_NET_SSID, "a network of thirty-two bytes ok") ==
         XIAOMI_BLE_NET_NOTHING);
  /* The password's last piece applies. */
  assert(text(&net, XIAOMI_BLE_NET_PASSWORD, "a password that takes three frames to send...") ==
         XIAOMI_BLE_NET_APPLIED);
  assert(!strcmp(net.candidate.ssid, "a network of thirty-two bytes ok"));
  assert(!strcmp(net.candidate.password, "a password that takes three frames to send..."));
  assert(!strcmp(net.candidate.region, "de") && !strcmp(net.candidate.country, "RO"));
  assert(!strcmp(net.candidate.timezone, "Europe/Bucharest"));
  assert(!strcmp(net.candidate.config, "wifi"));
  assert(!strcmp(net.candidate.bind_key, "0123456789abcdef0123456789abcdef"));
  assert(net.candidate.gmt_offset == 7200 && net.fill == 0);
  /* A second start while one runs changes nothing. */
  static const uint8_t other[8] = {9, 9, 9, 9, 9, 9, 9, 9};
  assert(frame(&net, 8, XIAOMI_BLE_NET_START, other, 8) == XIAOMI_BLE_NET_NOTHING);
  assert(net.candidate.account == 0x0102030405060708ull);
  /* An open network: applied without a password. */
  start(&net);
  assert(text(&net, XIAOMI_BLE_NET_SSID, "open") == XIAOMI_BLE_NET_NOTHING);
  assert(frame(&net, 0, XIAOMI_BLE_NET_APPLY, "", 0) == XIAOMI_BLE_NET_APPLIED);
  assert(net.candidate.password[0] == 0 && net.candidate.gmt_offset == 0);
  puts("xiaomi_ble_net: a whole set-up, in pieces and in one, applied by the password or alone");
}

static void limits(void) {
  xiaomi_ble_net_t net;
  static const uint8_t account[8] = {1};
  static const uint8_t bad_gmt[3] = {1, 2, 3}, far_gmt[4] = {0xc1, 0xa8, 0, 0}; /* 43201 */
  char longest[66];

  /* Nothing before a start, and no start but the exact one. */
  xiaomi_ble_net_reset(&net);
  assert(text(&net, XIAOMI_BLE_NET_SSID, "x") == XIAOMI_BLE_NET_NOTHING && !net.active);
  assert(frame(&net, 0, XIAOMI_BLE_NET_APPLY, "", 0) == XIAOMI_BLE_NET_NOTHING);
  assert(frame(&net, 7, XIAOMI_BLE_NET_START, account, 8) == XIAOMI_BLE_NET_NOTHING && !net.active);
  assert(frame(&net, 8, XIAOMI_BLE_NET_START, account, 7) == XIAOMI_BLE_NET_NOTHING && !net.active);
  assert(xiaomi_ble_net_frame(&net, account, 1) == XIAOMI_BLE_NET_NOTHING);
  assert(xiaomi_ble_net_frame(&net, NULL, 4) == XIAOMI_BLE_NET_NOTHING);
  /* 32 bytes of SSID and 64 of password fit; one more does not. */
  start(&net);
  memset(longest, 'p', 64);
  longest[64] = 0;
  assert(text(&net, XIAOMI_BLE_NET_PASSWORD, longest) == XIAOMI_BLE_NET_APPLIED);
  assert(strlen(net.candidate.password) == 64);
  start(&net);
  longest[64] = 'p';
  longest[65] = 0;
  assert(text(&net, XIAOMI_BLE_NET_PASSWORD, longest) == XIAOMI_BLE_NET_NOTHING);
  start(&net);
  longest[33] = 0;
  assert(text(&net, XIAOMI_BLE_NET_SSID, longest) == XIAOMI_BLE_NET_NOTHING);
  assert(net.candidate.ssid[0] == 'p' && net.fill == 18); /* the piece that overflowed dropped */
  /* The fixed-size fields: anything else is ignored, the offset becomes the stock's default. */
  start(&net);
  assert(frame(&net, 3, XIAOMI_BLE_NET_REGION, "deu", 2) == XIAOMI_BLE_NET_NOTHING);
  assert(frame(&net, 2, XIAOMI_BLE_NET_COUNTRY, "RO", 3) == XIAOMI_BLE_NET_NOTHING);
  assert(net.candidate.region[0] == 0 && net.candidate.country[0] == 0);
  assert(frame(&net, 3, XIAOMI_BLE_NET_GMT, bad_gmt, 3) == XIAOMI_BLE_NET_NOTHING);
  assert(frame(&net, 0, XIAOMI_BLE_NET_APPLY, "", 0) == XIAOMI_BLE_NET_APPLIED);
  assert(net.candidate.gmt_offset == 28800);
  start(&net);
  assert(frame(&net, 4, XIAOMI_BLE_NET_GMT, far_gmt, 4) == XIAOMI_BLE_NET_NOTHING);
  assert(frame(&net, 0, XIAOMI_BLE_NET_APPLY, "", 0) == XIAOMI_BLE_NET_APPLIED);
  assert(net.candidate.gmt_offset == 28800);
  start(&net);
  static const uint8_t west[4] = {0x40, 0x57, 0xff, 0xff}; /* -43200 */
  assert(frame(&net, 4, XIAOMI_BLE_NET_GMT, west, 4) == XIAOMI_BLE_NET_NOTHING);
  assert(frame(&net, 0, XIAOMI_BLE_NET_APPLY, "", 0) == XIAOMI_BLE_NET_APPLIED);
  assert(net.candidate.gmt_offset == -43200);
  /* Unknown types are ignored; a cancel drops everything. */
  assert(frame(&net, 1, 0x42, "x", 1) == XIAOMI_BLE_NET_NOTHING);
  assert(text(&net, XIAOMI_BLE_NET_SSID, "home") == XIAOMI_BLE_NET_NOTHING);
  assert(frame(&net, 0, XIAOMI_BLE_NET_CANCEL, "", 0) == XIAOMI_BLE_NET_CANCELLED);
  assert(!net.active && net.candidate.ssid[0] == 0);
  puts("xiaomi_ble_net: limits of 32 and 64 bytes, fixed fields, the offset's default, cancel");
}

int main(void) {
  whole_setup();
  limits();
  return 0;
}
