/* The vendor's advertisement (main/xiaomi_beacon.h). The values are made up for the test: the
 * layout is the public library's, the content of a purifier's advertisement is not known. */
#include "xiaomi_beacon.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static xiaomi_beacon_t sample(void) {
  xiaomi_beacon_t beacon = {0};
  beacon.product_id = 0x1234;
  beacon.version = 5;
  beacon.auth_mode = 2;
  beacon.frame_counter = 0x7a;
  beacon.has_mac = true;
  memcpy(beacon.mac, (const uint8_t[]){0x66, 0x55, 0x44, 0x33, 0x22, 0x11}, 6);
  return beacon;
}

int main(void) {
  uint8_t out[XIAOMI_BEACON_MAX];
  xiaomi_beacon_t beacon = sample();

  /* Unprovisioned, with the address: flags, then the service data under FE95. */
  const uint8_t unprovisioned[] = {0x02, 0x01, 0x06, 0x0e, 0x16, 0x95, 0xfe, 0x10, 0x58,
                                   0x34, 0x12, 0x7a, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11};
  memset(out, 0xaa, sizeof(out));
  assert(xiaomi_beacon_build(&beacon, out) == sizeof(unprovisioned));
  assert(memcmp(out, unprovisioned, sizeof(unprovisioned)) == 0);
  for (size_t i = sizeof(unprovisioned); i < sizeof(out); i++)
    assert(out[i] == 0); /* nothing of the caller's buffer is left behind it */

  /* Provisioned: the registered bit, nothing else differs. */
  beacon.registered = true;
  assert(xiaomi_beacon_build(&beacon, out) == sizeof(unprovisioned));
  assert(out[8] == 0x59);
  out[8] = 0x58;
  assert(memcmp(out, unprovisioned, sizeof(unprovisioned)) == 0);
  beacon.registered = false;
  beacon.bond_confirm = true;
  assert(xiaomi_beacon_build(&beacon, out) == sizeof(unprovisioned) && out[8] == 0x5a);
  beacon.bond_confirm = false;

  /* The capability byte follows the address and is announced in the frame control. */
  beacon.has_capability = true;
  beacon.capability = 0x0d;
  assert(xiaomi_beacon_build(&beacon, out) == sizeof(unprovisioned) + 1);
  assert(out[3] == 0x0f && out[7] == 0x30 && out[18] == 0x0d);

  /* Two bytes of the Wi-Fi address exactly when the capability announces them. */
  beacon.capability = 0x1d;
  assert(xiaomi_beacon_build(&beacon, out) == 0);
  beacon.has_wifi_mac = true;
  beacon.wifi_mac[0] = 0xc1;
  beacon.wifi_mac[1] = 0xc2;
  assert(xiaomi_beacon_build(&beacon, out) == XIAOMI_BEACON_LONGEST);
  assert(out[3] == 0x11 && out[18] == 0x1d && out[19] == 0xc1 && out[20] == 0xc2);
  beacon.capability = 0x0d;
  assert(xiaomi_beacon_build(&beacon, out) == 0);
  beacon.has_capability = false;
  assert(xiaomi_beacon_build(&beacon, out) == 0);
  beacon.has_wifi_mac = false;

  /* Without the address the frame is five bytes. */
  beacon.has_mac = false;
  assert(xiaomi_beacon_build(&beacon, out) == 12);
  assert(out[3] == 0x08 && out[7] == 0x00 && out[11] == 0x7a);

  /* Refused: no product number, fields that do not fit, no buffers. A refusal leaves no
   * advertisement in the buffer. */
  beacon = sample();
  beacon.product_id = 0;
  memset(out, 0xaa, sizeof(out));
  assert(xiaomi_beacon_build(&beacon, out) == 0);
  for (size_t i = 0; i < sizeof(out); i++)
    assert(out[i] == 0);
  beacon = sample();
  beacon.version = 16;
  assert(xiaomi_beacon_build(&beacon, out) == 0);
  beacon = sample();
  beacon.auth_mode = 4;
  assert(xiaomi_beacon_build(&beacon, out) == 0);
  beacon = sample();
  assert(xiaomi_beacon_build(NULL, out) == 0);
  assert(xiaomi_beacon_build(&beacon, NULL) == 0);

  /* Every combination of the fields fits a legacy advertisement and is announced correctly. */
  for (unsigned bits = 0; bits < 16; bits++) {
    beacon = sample();
    beacon.has_mac = bits & 1u;
    beacon.has_capability = (bits & 2u) != 0;
    beacon.capability = (bits & 4u) ? 0x18 : 0x01;
    beacon.has_wifi_mac = beacon.has_capability && (bits & 4u);
    beacon.registered = (bits & 8u) != 0;
    size_t length = xiaomi_beacon_build(&beacon, out);
    size_t expected = 12u + (beacon.has_mac ? 6u : 0u) + (beacon.has_capability ? 1u : 0u) +
                      (beacon.has_wifi_mac ? 2u : 0u);
    assert(length == expected && length <= XIAOMI_BEACON_LONGEST);
    assert(out[3] == length - 4);
    assert(((out[7] & 0x10) != 0) == beacon.has_mac);
    assert(((out[7] & 0x20) != 0) == beacon.has_capability);
    assert((out[7] & 0xcf) == 0); /* no encryption, object or mesh field is ever announced */
  }
  puts("vendor beacon tests passed");
  return 0;
}
