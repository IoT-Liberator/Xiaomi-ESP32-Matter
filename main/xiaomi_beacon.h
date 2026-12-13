#pragma once
/* The vendor's advertisement: one service-data element under the 16-bit identifier FE95.
 *
 * The layout is the one of the vendor's public library (MiEcosystem/mijia_ble_common,
 * mible_beacon.h and mible_beacon.c): two bytes of frame control, the product number, a frame
 * counter, then the fields the frame control announces. Which values a purifier sends in these
 * fields is not public and is not guessed here: the product number, the version, the
 * authentication mode and the capability byte are parameters, and a beacon without a product
 * number is refused (docs/XIAOMI_BLE.md). The encrypted object and the mesh field of the
 * library are not built. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The longest legacy advertisement. */
#define XIAOMI_BEACON_MAX 31u
/* Flags (3), element header (4), frame control, product number and counter (5), address (6),
 * capability (1), two bytes of the Wi-Fi address (2). */
#define XIAOMI_BEACON_LONGEST 21u

/* Bits 3 and 4 of the capability byte: the value 3 announces two bytes of the Wi-Fi address. */
#define XIAOMI_BEACON_CAPABILITY_BOND_MASK 0x18u

typedef struct {
  uint16_t product_id; /* 0: unknown, no beacon */
  uint8_t version;     /* 4 bits */
  uint8_t auth_mode;   /* 2 bits */
  bool registered;     /* the unit holds a registration */
  bool bond_confirm;
  uint8_t frame_counter;
  bool has_mac;
  uint8_t mac[6]; /* the advertiser's address, least significant byte first, as it is sent */
  bool has_capability;
  uint8_t capability;
  bool has_wifi_mac; /* required when the capability announces it, refused otherwise */
  uint8_t wifi_mac[2];
} xiaomi_beacon_t;

/* Writes the advertisement and returns its length; 0, and nothing a caller may send, when the
 * parameters cannot be encoded. */
size_t xiaomi_beacon_build(const xiaomi_beacon_t *beacon, uint8_t out[XIAOMI_BEACON_MAX]);

#ifdef __cplusplus
}
#endif
