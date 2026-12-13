#include "xiaomi_beacon.h"
#include <string.h>

/* Frame control, first byte. */
#define FC_MAC 0x10u
#define FC_CAPABILITY 0x20u
/* Frame control, second byte. */
#define FC_REGISTERED 0x01u
#define FC_BOND_CONFIRM 0x02u

size_t xiaomi_beacon_build(const xiaomi_beacon_t *beacon, uint8_t out[XIAOMI_BEACON_MAX]) {
  uint8_t frame[XIAOMI_BEACON_LONGEST - 7u];
  size_t length = 0;
  bool wifi_announced;

  if (beacon == NULL || out == NULL)
    return 0;
  memset(out, 0, XIAOMI_BEACON_MAX);
  wifi_announced =
      beacon->has_capability && (beacon->capability & XIAOMI_BEACON_CAPABILITY_BOND_MASK) ==
                                    XIAOMI_BEACON_CAPABILITY_BOND_MASK;
  if (beacon->product_id == 0 || beacon->version > 15u || beacon->auth_mode > 3u ||
      wifi_announced != beacon->has_wifi_mac)
    return 0;

  frame[length++] =
      (uint8_t)((beacon->has_mac ? FC_MAC : 0u) | (beacon->has_capability ? FC_CAPABILITY : 0u));
  frame[length++] = (uint8_t)((beacon->registered ? FC_REGISTERED : 0u) |
                              (beacon->bond_confirm ? FC_BOND_CONFIRM : 0u) |
                              (uint8_t)(beacon->auth_mode << 2) | (uint8_t)(beacon->version << 4));
  frame[length++] = (uint8_t)beacon->product_id;
  frame[length++] = (uint8_t)(beacon->product_id >> 8);
  frame[length++] = beacon->frame_counter;
  if (beacon->has_mac) {
    memcpy(frame + length, beacon->mac, sizeof(beacon->mac));
    length += sizeof(beacon->mac);
  }
  if (beacon->has_capability) {
    frame[length++] = beacon->capability;
    if (beacon->has_wifi_mac) {
      memcpy(frame + length, beacon->wifi_mac, sizeof(beacon->wifi_mac));
      length += sizeof(beacon->wifi_mac);
    }
  }

  out[0] = 2;    /* flags */
  out[1] = 0x01; /* AD type: flags */
  out[2] = 0x06; /* general discoverable, no BR/EDR */
  out[3] = (uint8_t)(3u + length);
  out[4] = 0x16; /* AD type: service data, 16-bit identifier */
  out[5] = 0x95;
  out[6] = 0xfe;
  memcpy(out + 7, frame, length);
  return 7u + length;
}
