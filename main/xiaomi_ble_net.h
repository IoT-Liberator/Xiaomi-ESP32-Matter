#pragma once
/* The provisioning frames a phone writes on the Wi-Fi characteristic after it registered or
 * logged in (docs/XIAOMI_BLE.md, "Wi-Fi provisioning"). Each frame, once decrypted, is
 * [length, type, data...]; a field longer than one frame comes in pieces, and the piece whose
 * first byte equals its own data length ends it. This file only collects the fields: what to
 * do with them is the Wi-Fi broker's (main/wifi_broker_platform.cpp). No heap, no NimBLE. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
  XIAOMI_BLE_NET_START = 0,    /* 8 bytes: the account's id, least significant byte first */
  XIAOMI_BLE_NET_SSID = 1,     /* up to 32 bytes */
  XIAOMI_BLE_NET_PASSWORD = 2, /* up to 64 bytes; its last piece applies the candidate */
  XIAOMI_BLE_NET_APPLY = 3,    /* applies the candidate without a password */
  XIAOMI_BLE_NET_CANCEL = 4,   /* drops the candidate */
  XIAOMI_BLE_NET_GMT = 5,      /* 4 bytes: the offset from UTC in seconds */
  XIAOMI_BLE_NET_REGION = 6,   /* 2 characters and a zero: the Cloud region */
  XIAOMI_BLE_NET_TIMEZONE = 7, /* up to 32 bytes: the zone's name */
  XIAOMI_BLE_NET_CONFIG = 8,   /* up to 32 bytes: the kind of set-up */
  XIAOMI_BLE_NET_BIND_KEY = 9, /* up to 64 bytes */
  XIAOMI_BLE_NET_COUNTRY = 10  /* 2 characters and a zero: the radio's country */
};

/* What the unit tells the phone, one byte on the Wi-Fi characteristic every second while a
 * set-up runs. IDLE is never sent. */
typedef enum {
  XIAOMI_BLE_NET_STATUS_STARTED = 0,
  XIAOMI_BLE_NET_STATUS_FAILED = 1,    /* no association within the time */
  XIAOMI_BLE_NET_STATUS_ADDRESSED = 2, /* associated and with an address */
  XIAOMI_BLE_NET_STATUS_CLOUD = 3,     /* the Cloud session is online */
  XIAOMI_BLE_NET_STATUS_BAD_SSID = 4,  /* nothing to connect to */
  XIAOMI_BLE_NET_STATUS_BAD_PASSWORD = 5,
  XIAOMI_BLE_NET_STATUS_IDLE = 6
} xiaomi_ble_net_status_t;

typedef struct xiaomi_ble_net_candidate {
  uint64_t account;
  int32_t gmt_offset; /* seconds */
  char region[3];     /* empty: not given */
  char country[3];    /* empty: not given */
  char ssid[33];
  char password[65];
  char timezone[33];
  char config[33];
  char bind_key[65];
} xiaomi_ble_net_candidate_t;

typedef enum {
  XIAOMI_BLE_NET_NOTHING, /* the frame was taken, or refused, and nothing else follows */
  XIAOMI_BLE_NET_APPLIED, /* the candidate is complete: hand it to the broker */
  XIAOMI_BLE_NET_CANCELLED
} xiaomi_ble_net_action_t;

typedef struct {
  bool active;  /* a start frame came */
  uint8_t fill; /* bytes of the field being collected, shared by all fields as on the stock unit */
  xiaomi_ble_net_candidate_t candidate;
} xiaomi_ble_net_t;

void xiaomi_ble_net_reset(xiaomi_ble_net_t *net);
xiaomi_ble_net_action_t xiaomi_ble_net_frame(xiaomi_ble_net_t *net, const uint8_t *frame,
                                             size_t length);

#ifdef __cplusplus
}
#endif
