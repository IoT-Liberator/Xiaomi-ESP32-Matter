#pragma once
/* The vendor's session on the unit: the provider ble_router.c hands the vendor's writes to,
 * around the registration and login of xiaomi_ble_auth.c (docs/XIAOMI_BLE.md, "Registration
 * and login"). It keeps the state of the one live session, the value of the version
 * characteristic and the notification the latest write answers with, for the coordinator to
 * send. No heap, no NimBLE, no storage: tested on the host. */
#include "ble_router.h"
#include "xiaomi_ble_auth.h"
#include "xiaomi_ble_net.h"
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  xiaomi_ble_auth_t auth;
  xiaomi_ble_auth_config_t config; /* what the next write is judged with */
  void (*random)(void *buffer, size_t size);
  uint32_t generation; /* the router's session the state belongs to */
  bool active;
  bool token_pending; /* the enrollment's token changed during the live session */
  uint8_t pending_token[XIAOMI_BLE_TOKEN_SIZE];
  bool version_set;
  uint8_t version[XIAOMI_BLE_VERSION_SIZE];
  struct {
    bool pending;
    uint16_t conn;
    uint32_t generation;
    uint8_t length;
    uint8_t data[XIAOMI_BLE_TOKEN_SIZE];
  } notification;
  xiaomi_ble_net_t net;           /* the provisioning frames of the authorised session */
  xiaomi_ble_net_action_t action; /* what the latest frame asks for, taken once */
} xiaomi_ble_session_t;

/* No token stored. `random` fills a buffer with random bytes (the login's nonce). */
void xiaomi_ble_session_init(xiaomi_ble_session_t *session, void (*random)(void *, size_t));
/* The token of the committed enrollment (NULL: none). A session in progress goes on with the
 * one it started with, unless it completes a registration; the next one starts with this one. */
void xiaomi_ble_session_set_token(xiaomi_ble_session_t *session, const uint8_t *token);
/* The notification of the token characteristic the latest write answers with, taken once.
 * False: none. */
static inline bool xiaomi_ble_session_take_notification(xiaomi_ble_session_t *session,
                                                        uint16_t *conn, uint32_t *generation,
                                                        uint8_t *data, size_t *length) {
  if (!session->notification.pending)
    return false;
  session->notification.pending = false;
  *conn = session->notification.conn;
  *generation = session->notification.generation;
  *length = session->notification.length;
  memcpy(data, session->notification.data, session->notification.length);
  return true;
}
/* What the provisioning frames asked for since the last call, taken once: APPLIED copies the
 * candidate to `candidate`. */
static inline xiaomi_ble_net_action_t
xiaomi_ble_session_take_action(xiaomi_ble_session_t *session,
                               xiaomi_ble_net_candidate_t *candidate) {
  xiaomi_ble_net_action_t action = session->action;
  session->action = XIAOMI_BLE_NET_NOTHING;
  if (action == XIAOMI_BLE_NET_APPLIED)
    *candidate = session->net.candidate;
  return action;
}
/* What the version characteristic reads: nothing until a registration completed, then the
 * version under the token it drew, until the next one or a restart. */
static inline size_t xiaomi_ble_session_version(const xiaomi_ble_session_t *session,
                                                uint8_t out[XIAOMI_BLE_VERSION_SIZE]) {
  if (!session->version_set)
    return 0;
  memcpy(out, session->version, XIAOMI_BLE_VERSION_SIZE);
  return XIAOMI_BLE_VERSION_SIZE;
}
/* The provider for ble_router_init(); its context is `session`. */
xiaomi_ble_auth_provider_t xiaomi_ble_session_provider(xiaomi_ble_session_t *session);

#ifdef __cplusplus
}
#endif
