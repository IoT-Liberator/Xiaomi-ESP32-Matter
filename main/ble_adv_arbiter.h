#pragma once
/* Who may use the one advertising set of the classic ESP32, and for how long.
 *
 * Matter's commissioning advertisement and the vendor's advertisement cannot be on air at the
 * same time: the chip has no extended advertising, so there is one advertising set
 * (docs/XIAOMI_BLE.md). This is the rule that shares it. It is a pure function of what Matter
 * has asked for, of the connections, of what the vendor side has to offer and of the time; the
 * NimBLE side (ble_coordinator.c) only carries out what it returns.
 *
 * The rule, in the order it is applied:
 *   1. While a Matter connection exists, the vendor's advertisement is never sent and a vendor
 *      connection is closed. A connection whose owner is not yet known counts as Matter's here.
 *   2. While Matter advertises at its fast interval, Matter's advertisement is the only one.
 *   3. While Matter advertises at its slow interval and the vendor side is unprovisioned, the
 *      two alternate: Matter first, and the vendor only for as long as Matter's own longest
 *      permitted interval allows.
 *   4. While Matter does not advertise, the vendor's advertisement is sent if the vendor side
 *      has something to offer and no vendor connection exists.
 * A vendor connection that is not authorised, and a connection that has not shown whose it is,
 * are closed when their time is up. */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Intervals are in the controller's unit of 0.625 ms; times are in milliseconds. */

/* Matter's slice of an alternation: four of its slow advertisements at the SDK's 500 ms. */
#define BLE_ADV_MATTER_SLICE_MS 2000u
/* The longest pause between two Matter advertisements that alternation may cause: the longest
 * slow advertising interval the Matter SDK itself allows (1920 units). A commissioner has to
 * find a unit that advertises this rarely anyway. */
#define BLE_ADV_MATTER_GAP_MAX_MS 1200u
/* The vendor's slice is what is left of that pause after Matter's own interval, at most this. */
#define BLE_ADV_VENDOR_SLICE_MAX_MS 700u
/* Below this the vendor's slice holds too few advertisements to be found: no alternation. */
#define BLE_ADV_VENDOR_SLICE_MIN_MS 300u
/* The vendor's interval inside a slice: 100 ms, seven advertisements in 700 ms. */
#define BLE_ADV_VENDOR_SLICE_ITVL 160u
/* The vendor's interval when Matter does not advertise: 250 ms unprovisioned, 1 s provisioned. */
#define BLE_ADV_VENDOR_UNPROVISIONED_ITVL 400u
#define BLE_ADV_VENDOR_PROVISIONED_ITVL 1600u
/* A vendor connection that has not been authorised is closed after this long: the time the
 * vendor's public library gives its own authentication (MIBLE_STD_SERVER_TIMEOUT). */
#define BLE_ADV_VENDOR_UNAUTHORISED_MS 15000u

typedef enum { BLE_ADV_NOBODY, BLE_ADV_MATTER, BLE_ADV_VENDOR } ble_adv_owner_t;

/* What Matter has asked the advertiser for. */
typedef enum { BLE_MATTER_ADV_IDLE, BLE_MATTER_ADV_FAST, BLE_MATTER_ADV_SLOW } ble_matter_adv_t;

/* What the vendor side has to offer to a phone. */
typedef enum {
  BLE_VENDOR_NOTHING,       /* disabled, not configured or failed: never advertised */
  BLE_VENDOR_UNPROVISIONED, /* can be registered */
  BLE_VENDOR_PROVISIONED    /* registered: can be logged in to */
} ble_vendor_offer_t;

typedef struct {
  ble_matter_adv_t matter;
  uint16_t matter_itvl_max;      /* the longest interval Matter asked for */
  uint32_t matter_since_ms;      /* when Matter last asked */
  uint8_t matter_connections;    /* connections made from Matter's advertisement */
  uint8_t vendor_connections;    /* connections made from the vendor's advertisement */
  uint8_t contested_connections; /* connections made while the advertisement was being changed */
  uint32_t contested_since_ms;   /* when the latest of them was made */
  bool vendor_authorised;        /* the vendor connection has an authorised session */
  uint32_t vendor_connected_ms;  /* when the vendor connection was made */
  ble_vendor_offer_t vendor;
  uint32_t now_ms;
} ble_adv_inputs_t;

typedef struct {
  ble_adv_owner_t owner; /* whose advertisement is to be on air */
  uint16_t itvl;         /* the vendor's interval; Matter's intervals are Matter's own */
  uint32_t hold_ms;      /* decide again after this long; 0: when an input changes */
  bool close_vendor;     /* the vendor connection is to be closed now */
  bool close_contested;  /* the connections of unknown owner are to be closed now */
} ble_adv_decision_t;

ble_adv_decision_t ble_adv_arbitrate(const ble_adv_inputs_t *in);

/* Matter's request, from the parameters it gave: fast at or below the SDK's fast maximum. */
ble_matter_adv_t ble_adv_classify_matter(bool active, uint16_t itvl_min, uint16_t fast_itvl_max);

/* The vendor's slice beside a Matter advertisement of this interval; 0: no alternation. */
uint32_t ble_adv_vendor_slice_ms(uint16_t matter_itvl_max);

#ifdef __cplusplus
}
#endif
