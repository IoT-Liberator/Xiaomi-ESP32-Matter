#include "ble_router.h"

static xiaomi_ble_auth_result_t refuse_write(void *context, uint16_t conn, uint32_t generation,
                                             uint8_t channel, const uint8_t *data, size_t length) {
  xiaomi_ble_auth_result_t result = {XIAOMI_BLE_AUTH_REFUSED, conn, generation};
  (void)context;
  (void)channel;
  (void)data;
  (void)length;
  return result;
}

static void refuse_closed(void *context, uint32_t generation) {
  (void)context;
  (void)generation;
}

const xiaomi_ble_auth_provider_t xiaomi_ble_auth_refuse = {refuse_write, refuse_closed, NULL};

static void count_refusal(ble_router_t *router) {
  if (router->refused != UINT16_MAX)
    router->refused++;
}

static void end_session(ble_router_t *router) {
  if (router->session_open && router->provider != NULL && router->provider->closed != NULL)
    router->provider->closed(router->provider->context, router->generation);
  router->session_open = false;
  router->authorised = false;
  router->subscribed = 0;
  router->generation++;
}

static void begin_session(ble_router_t *router, uint16_t conn, uint32_t now_ms) {
  router->vendor_conn = conn;
  router->vendor_connected_ms = now_ms;
  router->generation++;
  router->subscribed = 0;
  router->authorised = false;
  router->session_open = true;
}

void ble_router_init(ble_router_t *router, const xiaomi_ble_auth_provider_t *provider) {
  for (size_t i = 0; i < BLE_ROUTER_CONNECTIONS; i++) {
    router->slots[i].conn = BLE_ROUTER_NO_CONNECTION;
    router->slots[i].owner = BLE_OWNER_NONE;
  }
  router->provider = provider;
  router->vendor_conn = BLE_ROUTER_NO_CONNECTION;
  router->generation = 0;
  router->vendor_connected_ms = 0;
  router->contested_ms = 0;
  router->subscribed = 0;
  router->session_open = false;
  router->authorised = false;
  router->refused = 0;
}

ble_owner_t ble_router_owner(const ble_router_t *router, uint16_t conn) {
  if (conn != BLE_ROUTER_NO_CONNECTION)
    for (size_t i = 0; i < BLE_ROUTER_CONNECTIONS; i++)
      if (router->slots[i].conn == conn)
        return (ble_owner_t)router->slots[i].owner;
  return BLE_OWNER_NONE;
}

uint16_t ble_router_find(const ble_router_t *router, ble_owner_t owner) {
  for (size_t i = 0; i < BLE_ROUTER_CONNECTIONS; i++)
    if (router->slots[i].conn != BLE_ROUTER_NO_CONNECTION && router->slots[i].owner == owner)
      return router->slots[i].conn;
  return BLE_ROUTER_NO_CONNECTION;
}

uint8_t ble_router_count(const ble_router_t *router, ble_owner_t owner) {
  uint8_t count = 0;
  for (size_t i = 0; i < BLE_ROUTER_CONNECTIONS; i++)
    if (router->slots[i].conn != BLE_ROUTER_NO_CONNECTION && router->slots[i].owner == owner)
      count++;
  return count;
}

ble_owner_t ble_router_disconnected(ble_router_t *router, uint16_t conn) {
  ble_owner_t owner = BLE_OWNER_NONE;
  if (conn == BLE_ROUTER_NO_CONNECTION)
    return owner;
  for (size_t i = 0; i < BLE_ROUTER_CONNECTIONS; i++)
    if (router->slots[i].conn == conn) {
      owner = (ble_owner_t)router->slots[i].owner;
      router->slots[i].conn = BLE_ROUTER_NO_CONNECTION;
      router->slots[i].owner = BLE_OWNER_NONE;
    }
  if (conn == router->vendor_conn) {
    end_session(router);
    router->vendor_conn = BLE_ROUTER_NO_CONNECTION;
  }
  return owner;
}

bool ble_router_connected(ble_router_t *router, uint16_t conn, ble_owner_t owner, uint32_t now_ms) {
  if (conn == BLE_ROUTER_NO_CONNECTION || owner == BLE_OWNER_NONE)
    return false;
  /* A handle that is still in the table was reused: its old connection is gone. */
  (void)ble_router_disconnected(router, conn);
  if (owner == BLE_OWNER_VENDOR && router->vendor_conn != BLE_ROUTER_NO_CONNECTION)
    return false;
  for (size_t i = 0; i < BLE_ROUTER_CONNECTIONS; i++)
    if (router->slots[i].conn == BLE_ROUTER_NO_CONNECTION) {
      router->slots[i].conn = conn;
      router->slots[i].owner = (uint8_t)owner;
      if (owner == BLE_OWNER_VENDOR)
        begin_session(router, conn, now_ms);
      if (owner == BLE_OWNER_CONTESTED)
        router->contested_ms = now_ms;
      return true;
    }
  return false;
}

bool ble_router_admits(ble_router_t *router, uint16_t conn, ble_owner_t attribute_owner,
                       uint32_t now_ms) {
  ble_owner_t owner = ble_router_owner(router, conn);
  bool admitted;

  if (owner == BLE_OWNER_CONTESTED &&
      (attribute_owner == BLE_OWNER_MATTER ||
       (attribute_owner == BLE_OWNER_VENDOR && router->vendor_conn == BLE_ROUTER_NO_CONNECTION))) {
    /* The first attribute it touches says whose advertisement it answered. */
    for (size_t i = 0; i < BLE_ROUTER_CONNECTIONS; i++)
      if (router->slots[i].conn == conn)
        router->slots[i].owner = (uint8_t)attribute_owner;
    if (attribute_owner == BLE_OWNER_VENDOR)
      begin_session(router, conn, now_ms);
    owner = attribute_owner;
  }
  admitted = attribute_owner == BLE_OWNER_VENDOR
                 ? owner == BLE_OWNER_VENDOR && conn == router->vendor_conn
                 : attribute_owner == BLE_OWNER_MATTER && owner != BLE_OWNER_VENDOR &&
                       owner != BLE_OWNER_CONTESTED;
  if (!admitted)
    count_refusal(router);
  return admitted;
}

void ble_router_revoke_vendor(ble_router_t *router) {
  if (router->vendor_conn != BLE_ROUTER_NO_CONNECTION && router->session_open)
    end_session(router);
}

void ble_router_subscribed(ble_router_t *router, uint16_t conn, uint8_t channel, bool notify) {
  if (conn == BLE_ROUTER_NO_CONNECTION || conn != router->vendor_conn || !router->session_open ||
      channel >= XIAOMI_BLE_CHANNELS)
    return;
  if (notify)
    router->subscribed |= (uint8_t)(1u << channel);
  else
    router->subscribed &= (uint8_t)(0xffu ^ (1u << channel));
}

bool ble_router_can_notify(const ble_router_t *router, uint16_t conn, uint32_t generation,
                           uint8_t channel) {
  return conn != BLE_ROUTER_NO_CONNECTION && conn == router->vendor_conn && router->session_open &&
         generation == router->generation && channel < XIAOMI_BLE_CHANNELS &&
         (router->subscribed & (1u << channel)) != 0;
}

xiaomi_ble_write_t ble_router_vendor_write(ble_router_t *router, uint16_t conn, uint8_t channel,
                                           const uint8_t *data, size_t length) {
  xiaomi_ble_auth_result_t result;
  uint32_t generation = router->generation;
  xiaomi_ble_write_t refusal = XIAOMI_BLE_WRITE_REFUSED;

  if (conn == BLE_ROUTER_NO_CONNECTION || conn != router->vendor_conn ||
      ble_router_owner(router, conn) != BLE_OWNER_VENDOR)
    refusal = XIAOMI_BLE_WRITE_NOT_OWNER;
  else if (channel != XIAOMI_BLE_CH_TOKEN && channel != XIAOMI_BLE_CH_WIFI &&
           channel != XIAOMI_BLE_CH_CONTROL)
    refusal = XIAOMI_BLE_WRITE_BAD_CHANNEL;
  else if (data == NULL || length == 0 || length > XIAOMI_BLE_WRITE_MAX)
    refusal = XIAOMI_BLE_WRITE_BAD_LENGTH;
  else if (router->session_open && router->provider != NULL && router->provider->write != NULL) {
    result =
        router->provider->write(router->provider->context, conn, generation, channel, data, length);
    /* A verdict counts only for the session it was asked in, and only if that session is
     * still the live one. */
    if (result.conn == conn && result.generation == generation &&
        router->generation == generation && router->vendor_conn == conn && router->session_open) {
      switch (result.verdict) {
      case XIAOMI_BLE_AUTH_REGISTERED:
      case XIAOMI_BLE_AUTH_LOGGED_IN:
        router->authorised = true;
        return XIAOMI_BLE_WRITE_ACCEPTED;
      case XIAOMI_BLE_AUTH_PENDING:
        /* A new exchange began: what was authorised before is not any more. */
        router->authorised = false;
        return XIAOMI_BLE_WRITE_ACCEPTED;
      case XIAOMI_BLE_AUTH_FAILED:
        router->authorised = false;
        refusal = XIAOMI_BLE_WRITE_FAILED;
        break;
      case XIAOMI_BLE_AUTH_FRAME:
        if (router->authorised)
          return XIAOMI_BLE_WRITE_ACCEPTED;
        break;
      case XIAOMI_BLE_AUTH_UNHANDLED:
        if (router->authorised)
          refusal = XIAOMI_BLE_WRITE_NO_HANDLER;
        break;
      default:
        break;
      }
    }
  }
  count_refusal(router);
  return refusal;
}
