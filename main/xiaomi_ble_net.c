#include "xiaomi_ble_net.h"
#include <string.h>

void xiaomi_ble_net_reset(xiaomi_ble_net_t *net) { memset(net, 0, sizeof(*net)); }

/* One piece of a text field: appended while it fits, the field closed by the piece whose
 * length byte equals its data length (true). A piece that does not fit is dropped. */
static bool collect(xiaomi_ble_net_t *net, char *field, size_t capacity, const uint8_t *frame,
                    size_t size) {
  if (net->fill + size >= capacity)
    return false;
  memcpy(field + net->fill, frame + 2, size);
  net->fill = (uint8_t)(net->fill + size);
  if (size != frame[0])
    return false;
  field[net->fill] = 0;
  net->fill = 0;
  return true;
}

/* A two-character code and its zero, in one piece. */
static void code(char field[3], const uint8_t *frame, size_t size) {
  if (size == 3 && frame[0] == 3)
    memcpy(field, frame + 2, 3);
}

static xiaomi_ble_net_action_t apply(xiaomi_ble_net_t *net) {
  /* An offset beyond twelve hours either way is replaced, as on the stock unit, by eight. */
  if ((uint32_t)net->candidate.gmt_offset + 43200u > 86400u)
    net->candidate.gmt_offset = 28800;
  return XIAOMI_BLE_NET_APPLIED;
}

xiaomi_ble_net_action_t xiaomi_ble_net_frame(xiaomi_ble_net_t *net, const uint8_t *frame,
                                             size_t length) {
  xiaomi_ble_net_candidate_t *c = &net->candidate;
  size_t size;

  if (frame == NULL || length < 2)
    return XIAOMI_BLE_NET_NOTHING;
  size = length - 2;
  if (frame[1] == XIAOMI_BLE_NET_START && size == 8 && frame[0] == 8) {
    /* A second start while one runs is ignored. */
    if (!net->active) {
      xiaomi_ble_net_reset(net);
      net->active = true;
      for (size_t i = 0; i < 8; i++)
        c->account |= (uint64_t)frame[2 + i] << (8 * i);
    }
    return XIAOMI_BLE_NET_NOTHING;
  }
  if (!net->active)
    return XIAOMI_BLE_NET_NOTHING;
  switch (frame[1]) {
  case XIAOMI_BLE_NET_SSID:
    collect(net, c->ssid, sizeof(c->ssid), frame, size);
    break;
  case XIAOMI_BLE_NET_PASSWORD:
    if (collect(net, c->password, sizeof(c->password), frame, size))
      return apply(net);
    break;
  case XIAOMI_BLE_NET_APPLY:
    return apply(net);
  case XIAOMI_BLE_NET_CANCEL:
    xiaomi_ble_net_reset(net);
    return XIAOMI_BLE_NET_CANCELLED;
  case XIAOMI_BLE_NET_GMT:
    if (size == 4 && frame[0] == 4)
      c->gmt_offset = (int32_t)((uint32_t)frame[2] | (uint32_t)frame[3] << 8 |
                                (uint32_t)frame[4] << 16 | (uint32_t)frame[5] << 24);
    else
      c->gmt_offset = INT32_MAX;
    break;
  case XIAOMI_BLE_NET_REGION:
    code(c->region, frame, size);
    break;
  case XIAOMI_BLE_NET_TIMEZONE:
    collect(net, c->timezone, sizeof(c->timezone), frame, size);
    break;
  case XIAOMI_BLE_NET_CONFIG:
    collect(net, c->config, sizeof(c->config), frame, size);
    break;
  case XIAOMI_BLE_NET_BIND_KEY:
    collect(net, c->bind_key, sizeof(c->bind_key), frame, size);
    break;
  case XIAOMI_BLE_NET_COUNTRY:
    code(c->country, frame, size);
    break;
  default:
    break;
  }
  return XIAOMI_BLE_NET_NOTHING;
}
