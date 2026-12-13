#include "xiaomi_ble_session.h"
#include <string.h>

/* The two enumerations name the same characteristics with the same numbers. */
_Static_assert((int)XIAOMI_BLE_AUTH_ON_TOKEN == (int)XIAOMI_BLE_CH_TOKEN &&
                   (int)XIAOMI_BLE_AUTH_ON_WIFI == (int)XIAOMI_BLE_CH_WIFI &&
                   (int)XIAOMI_BLE_AUTH_ON_CONTROL == (int)XIAOMI_BLE_CH_CONTROL,
               "channel numbers");

void xiaomi_ble_session_init(xiaomi_ble_session_t *session, void (*random)(void *, size_t)) {
  memset(session, 0, sizeof(*session));
  xiaomi_ble_auth_init(&session->auth, NULL);
  session->random = random;
}

static void store_token(xiaomi_ble_session_t *session, const uint8_t *token) {
  if (token != NULL)
    memcpy(session->auth.saved, token, XIAOMI_BLE_TOKEN_SIZE);
  else
    memset(session->auth.saved, 0xff, XIAOMI_BLE_TOKEN_SIZE);
  memcpy(session->auth.token, session->auth.saved, XIAOMI_BLE_TOKEN_SIZE);
}

void xiaomi_ble_session_set_token(xiaomi_ble_session_t *session, const uint8_t *token) {
  if (!session->active) {
    store_token(session, token);
    return;
  }
  session->token_pending = true;
  if (token != NULL)
    memcpy(session->pending_token, token, XIAOMI_BLE_TOKEN_SIZE);
  else
    memset(session->pending_token, 0xff, XIAOMI_BLE_TOKEN_SIZE);
}

static xiaomi_ble_auth_result_t session_write(void *context, uint16_t conn, uint32_t generation,
                                              uint8_t channel, const uint8_t *data, size_t length) {
  xiaomi_ble_session_t *session = context;
  xiaomi_ble_auth_result_t result = {XIAOMI_BLE_AUTH_REFUSED, conn, generation};
  xiaomi_ble_auth_out_t out;
  uint8_t nonce[4] = {0};
  xiaomi_ble_net_action_t action;

  if (channel != XIAOMI_BLE_CH_TOKEN && channel != XIAOMI_BLE_CH_WIFI &&
      channel != XIAOMI_BLE_CH_CONTROL)
    return result;
  if (channel == XIAOMI_BLE_CH_CONTROL && session->random != NULL)
    session->random(nonce, sizeof(nonce));
  /* The router's session changed: this one starts from the stored token. */
  if (!session->active || session->generation != generation) {
    if (session->token_pending)
      store_token(session, session->pending_token);
    session->token_pending = false;
    xiaomi_ble_auth_begin(&session->auth);
    xiaomi_ble_net_reset(&session->net);
    session->action = XIAOMI_BLE_NET_NOTHING;
    session->generation = generation;
    session->active = true;
  }
  session->notification.pending = false;
  out = xiaomi_ble_auth_write(&session->auth, &session->config, (xiaomi_ble_auth_channel_t)channel,
                              data, length, nonce);
  if (out.notify) {
    session->notification.pending = true;
    session->notification.conn = conn;
    session->notification.generation = generation;
    session->notification.length = (uint8_t)out.length;
    memcpy(session->notification.data, out.data, out.length);
  }
  if (out.version) {
    memcpy(session->version, out.version_value, XIAOMI_BLE_VERSION_SIZE);
    session->version_set = true;
  }
  switch (out.step) {
  case XIAOMI_BLE_STEP_PENDING:
    result.verdict = XIAOMI_BLE_AUTH_PENDING;
    break;
  case XIAOMI_BLE_STEP_FAILED:
    result.verdict = XIAOMI_BLE_AUTH_FAILED;
    break;
  case XIAOMI_BLE_STEP_REGISTERED:
    /* Newer than what the enrollment said during the session. */
    session->token_pending = false;
    result.verdict = XIAOMI_BLE_AUTH_REGISTERED;
    /* Completed by the set-up's first frame: that frame counts as well. */
    if (out.frame_length != 0)
      (void)xiaomi_ble_net_frame(&session->net, out.frame, out.frame_length);
    break;
  case XIAOMI_BLE_STEP_LOGGED_IN:
    result.verdict = XIAOMI_BLE_AUTH_LOGGED_IN;
    break;
  case XIAOMI_BLE_STEP_FRAME:
    /* A provisioning frame, decrypted. */
    action = xiaomi_ble_net_frame(&session->net, out.frame, out.frame_length);
    if (action != XIAOMI_BLE_NET_NOTHING)
      session->action = action;
    result.verdict = XIAOMI_BLE_AUTH_FRAME;
    break;
  default:
    break;
  }
  return result;
}

static void session_closed(void *context, uint32_t generation) {
  xiaomi_ble_session_t *session = context;
  if (!session->active || session->generation != generation)
    return;
  xiaomi_ble_auth_abort(&session->auth);
  session->active = false;
  session->notification.pending = false;
  /* A candidate already handed over goes on; one still being written is dropped. */
  xiaomi_ble_net_reset(&session->net);
  if (session->token_pending)
    store_token(session, session->pending_token);
  session->token_pending = false;
}

xiaomi_ble_auth_provider_t xiaomi_ble_session_provider(xiaomi_ble_session_t *session) {
  xiaomi_ble_auth_provider_t provider = {session_write, session_closed, session};
  return provider;
}
