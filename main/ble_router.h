#pragma once
/* Which stack a Bluetooth LE connection belongs to, and the vendor's one session.
 *
 * Matter's service and the vendor's service are on one NimBLE host, and a phone that connects
 * can see both. A connection belongs to the stack whose advertisement it answered, for as long
 * as it lives: the advertiser hands NimBLE that owner with the advertisement, and NimBLE hands
 * it back with every event of the connection (ble_coordinator.c). This module keeps the table,
 * answers whether an attribute of one stack may be touched over a connection of the other
 * (never), and holds the vendor session: its generation, its subscriptions and whether it is
 * authorised. No heap, no NimBLE types: it is tested on the host. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BLE_ROUTER_NO_CONNECTION 0xffffu
/* One entry per connection the host can hold: ble_coordinator.c refuses to compile when
 * CONFIG_BT_NIMBLE_MAX_CONNECTIONS is larger. */
#define BLE_ROUTER_CONNECTIONS 3

typedef enum {
  BLE_OWNER_NONE,
  BLE_OWNER_MATTER,
  BLE_OWNER_VENDOR,
  /* Made in the moment the advertisement was changed from one stack's to the other's: the
   * host cannot tell which of the two it answered. It is nobody's until it touches an
   * attribute of one of the stacks, and then that stack's. */
  BLE_OWNER_CONTESTED
} ble_owner_t;

/* The vendor service's characteristics (docs/XIAOMI_BLE.md, "The vendor's service"). Writes
 * are taken on the token, Wi-Fi and control characteristics. */
enum {
  XIAOMI_BLE_CH_TOKEN,   /* 0001: write, notify; 12 bytes */
  XIAOMI_BLE_CH_PRODUCT, /* 0002: read */
  XIAOMI_BLE_CH_VERSION, /* 0004: read; 20 bytes */
  XIAOMI_BLE_CH_WIFI,    /* 0005: write, notify; 20 bytes */
  XIAOMI_BLE_CH_CONTROL, /* 0010: write; 4 bytes */
  XIAOMI_BLE_CHANNELS
};
/* The longest value written in one piece: what fits the smallest ATT packet (23 - 3), which is
 * also the longest value of the service's characteristics. */
#define XIAOMI_BLE_WRITE_MAX 20u

/* What an authentication provider concluded from one write. Only the two verified completions
 * authorise, and only for the connection and generation they name. */
typedef enum {
  XIAOMI_BLE_AUTH_REFUSED,
  XIAOMI_BLE_AUTH_PENDING,    /* the exchange goes on; nothing is authorised yet */
  XIAOMI_BLE_AUTH_REGISTERED, /* a registration was verified and completed */
  XIAOMI_BLE_AUTH_LOGGED_IN,  /* a login with the saved key was verified */
  XIAOMI_BLE_AUTH_FAILED,     /* the exchange failed: nothing is authorised any more */
  XIAOMI_BLE_AUTH_UNHANDLED,  /* an authorised frame that nothing handles */
  XIAOMI_BLE_AUTH_FRAME       /* an authorised frame the provider took */
} xiaomi_ble_auth_verdict_t;

typedef struct {
  xiaomi_ble_auth_verdict_t verdict;
  uint16_t conn;
  uint32_t generation;
} xiaomi_ble_auth_result_t;

/* The authentication of the vendor's protocol (issue #16): xiaomi_ble_session.c on the unit.
 * xiaomi_ble_auth_refuse authorises nothing. Every write of a live session reaches the provider,
 * an authorised one too: a new login can start in it, and its frames are the provider's. */
typedef struct {
  xiaomi_ble_auth_result_t (*write)(void *context, uint16_t conn, uint32_t generation,
                                    uint8_t channel, const uint8_t *data, size_t length);
  /* The session of this generation is over: forget everything derived in it. */
  void (*closed)(void *context, uint32_t generation);
  void *context;
} xiaomi_ble_auth_provider_t;

extern const xiaomi_ble_auth_provider_t xiaomi_ble_auth_refuse;

typedef enum {
  XIAOMI_BLE_WRITE_ACCEPTED,
  XIAOMI_BLE_WRITE_NOT_OWNER,   /* not the vendor's connection */
  XIAOMI_BLE_WRITE_BAD_CHANNEL, /* not a characteristic that takes writes */
  XIAOMI_BLE_WRITE_BAD_LENGTH,
  XIAOMI_BLE_WRITE_REFUSED,   /* the provider refused, or the session was revoked */
  XIAOMI_BLE_WRITE_FAILED,    /* taken, and the exchange failed: the answer says so */
  XIAOMI_BLE_WRITE_NO_HANDLER /* authorised, but nothing handles the frame */
} xiaomi_ble_write_t;

typedef struct {
  struct {
    uint16_t conn;
    uint8_t owner;
  } slots[BLE_ROUTER_CONNECTIONS];
  const xiaomi_ble_auth_provider_t *provider;
  uint16_t vendor_conn;
  uint32_t generation; /* changes whenever a vendor session begins or ends */
  uint32_t vendor_connected_ms;
  uint32_t contested_ms; /* when the latest connection of unknown owner was made */
  uint8_t subscribed;    /* one bit per channel */
  bool session_open;     /* false once revoked, although the link may still be up */
  bool authorised;
  uint16_t refused; /* writes and accesses refused, for diagnostics; stops at its maximum */
} ble_router_t;

void ble_router_init(ble_router_t *router, const xiaomi_ble_auth_provider_t *provider);

/* A connection was made from the advertisement of this owner. False: it was not recorded (a
 * second vendor connection, or no room); a vendor connection is then to be closed. */
bool ble_router_connected(ble_router_t *router, uint16_t conn, ble_owner_t owner, uint32_t now_ms);
/* The connection is gone; returns whose it was. A vendor session ends with it. */
ble_owner_t ble_router_disconnected(ble_router_t *router, uint16_t conn);
ble_owner_t ble_router_owner(const ble_router_t *router, uint16_t conn);
uint8_t ble_router_count(const ble_router_t *router, ble_owner_t owner);

/* The first connection of this owner, or BLE_ROUTER_NO_CONNECTION. */
uint16_t ble_router_find(const ble_router_t *router, ble_owner_t owner);

/* May an attribute of this stack be touched over this connection? The vendor's only over the
 * vendor's connection; Matter's over any connection that is not the vendor's. A connection of
 * unknown owner becomes this stack's by the attempt, unless that would be a second vendor
 * connection; as the vendor's it starts a session at now_ms. */
bool ble_router_admits(ble_router_t *router, uint16_t conn, ble_owner_t attribute_owner,
                       uint32_t now_ms);

/* The session ends now, before the link is down: nothing stays authorised or subscribed. */
void ble_router_revoke_vendor(ble_router_t *router);

void ble_router_subscribed(ble_router_t *router, uint16_t conn, uint8_t channel, bool notify);
/* May a notification derived in this generation still be sent on this channel? */
bool ble_router_can_notify(const ble_router_t *router, uint16_t conn, uint32_t generation,
                           uint8_t channel);

xiaomi_ble_write_t ble_router_vendor_write(ble_router_t *router, uint16_t conn, uint8_t channel,
                                           const uint8_t *data, size_t length);

#ifdef __cplusplus
}
#endif
