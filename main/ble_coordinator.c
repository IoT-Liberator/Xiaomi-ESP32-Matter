/* See ble_coordinator.h. The rules are in ble_adv_arbiter.c and ble_router.c; this file is the
 * NimBLE side of them. Nothing here allocates: the state is static and sized at build time. */
#include "ble_coordinator.h"
#include "ble_router.h"
#include "host/ble_hs.h"
#include "xiaomi_beacon.h"
#include "xiaomi_ble_session.h"
#include <string.h>
#ifndef BLE_COORDINATOR_HOST_TEST
#include "sdkconfig.h"
#endif

/* One Matter connection and the vendor's one connection at the same time. */
#if CONFIG_BT_NIMBLE_MAX_CONNECTIONS < 2
#error "The coordinator needs two NimBLE connections"
#endif
#if CONFIG_BT_NIMBLE_MAX_CONNECTIONS > BLE_ROUTER_CONNECTIONS
#error "The connection table is smaller than the number of NimBLE connections"
#endif

#define MATTER_SERVICE_UUID 0xfff6u
/* Matter's service has two characteristics, three with the additional-data one. */
#define MATTER_CHARACTERISTICS_MAX 4
/* After Matter stopped or a connection ended, Matter usually asks again within one pass of its
 * own state machine: wait this long before giving the air to the vendor. */
#define SETTLE_MS 100u
/* When the host is not ready, or an advertisement could not be stopped or started. */
#define RETRY_MS 1000u
/* A connection reported this soon after the advertisement was changed from one stack's to the
 * other's may have been made from either: the controller had accepted it before the change,
 * and NimBLE hands it to whoever advertises when its event is processed. */
#define AMBIGUOUS_MS 100u
#define ADV_DATA_MAX 31
/* While a Wi-Fi set-up runs, the phone is told its status this often. */
#define STATUS_MS 1000u

int __real_ble_gap_adv_start(uint8_t own_addr_type, const ble_addr_t *direct_addr,
                             int32_t duration_ms, const struct ble_gap_adv_params *adv_params,
                             ble_gap_event_fn *cb, void *cb_arg);
int __real_ble_gap_adv_stop(void);
int __real_ble_gap_adv_active(void);
int __real_ble_gap_adv_set_data(const uint8_t *data, int data_len);
int __real_ble_gap_adv_rsp_set_data(const uint8_t *data, int data_len);
int __real_ble_gatts_add_svcs(const struct ble_gatt_svc_def *svcs);

static struct {
  bool engaged;
  bool released; /* handed back for the stack's shutdown: never engaged again until a restart */
  bool matter_active;          /* what NimBLE would answer Matter, were Matter alone */
  bool controller_data_vendor; /* the controller holds the vendor's advertisement data */
  bool controller_rsp_vendor;  /* the controller's scan response was emptied for the vendor */
  bool vendor_failed;          /* the vendor's advertisement failed once: none until restart */
  uint8_t on_air;              /* ble_adv_owner_t */
  uint8_t stopped;             /* ble_adv_owner_t: whose advertisement was stopped last */
  uint8_t matter_own_addr_type;
  uint8_t matter_data_len;
  uint8_t matter_rsp_len;
  uint8_t frame_counter;
  uint16_t on_air_itvl;
  uint32_t matter_since_ms;
  uint32_t stopped_ms;
  struct ble_gap_adv_params matter_params;
  ble_gap_event_fn *matter_cb;
  void *matter_cb_arg;
  uint8_t matter_data[ADV_DATA_MAX];
  uint8_t matter_rsp[ADV_DATA_MAX];
  ble_router_t router;
  xiaomi_ble_session_t session;
  xiaomi_ble_auth_provider_t provider;
  bool provisioning;         /* a candidate went to the broker in the live vendor session */
  uint32_t provisioning_gen; /* that session */
  uint32_t status_ms;        /* when the status was sent last */
} state;

/* Arms the timer, never once Bluetooth LE was handed back: the stack's shutdown deletes the queue
 * the timer posts to, and it still reports the end of Matter's advertisement on the way. */
static void arm(uint32_t delay_ms) {
  if (!state.released)
    ble_coordinator_port_arm(delay_ms);
}
/* The candidate a frame completed, between the session and the broker. */
static xiaomi_ble_net_candidate_t candidate;

/* Written by any task, read under the lock: one byte. */
static volatile uint8_t requested_offer = BLE_VENDOR_NOTHING;
/* The registration of the committed enrollment, written by one task at a time (the
 * enrollment's own lock) and taken under the coordinator's: the bytes first, then the flag. A
 * write that races a take raises the flag again after it, and the next take has the whole
 * token. */
static uint8_t requested_token[XIAOMI_BLE_TOKEN_SIZE];
static bool requested_token_present;
static bool token_changed;

static uint16_t product_id(uint16_t *version_number);

/* Nothing is offered before there is a product number to advertise: the MCU gives it some
 * seconds after the start (`ble_config set`), and the offer begins then. */
static ble_vendor_offer_t effective_offer(void) {
  return state.vendor_failed || product_id(NULL) == 0 ? BLE_VENDOR_NOTHING
                                                      : (ble_vendor_offer_t)requested_offer;
}

/* An offer that waits for the MCU's product number. */
static bool waiting_for_product(void) {
  return !state.vendor_failed && requested_offer != BLE_VENDOR_NOTHING && product_id(NULL) == 0;
}

/* The vendor's service: identifier FE95 and the five characteristics of the purifier's own
 * (docs/XIAOMI_BLE.md, "The vendor's service"). The identifiers are constants in flash. */
static const ble_uuid16_t vendor_service_uuid = BLE_UUID16_INIT(0xfe95);
static const ble_uuid16_t vendor_chr_uuids[XIAOMI_BLE_CHANNELS] = {
    [XIAOMI_BLE_CH_TOKEN] = BLE_UUID16_INIT(0x0001),
    [XIAOMI_BLE_CH_PRODUCT] = BLE_UUID16_INIT(0x0002),
    [XIAOMI_BLE_CH_VERSION] = BLE_UUID16_INIT(0x0004),
    [XIAOMI_BLE_CH_WIFI] = BLE_UUID16_INIT(0x0005),
    [XIAOMI_BLE_CH_CONTROL] = BLE_UUID16_INIT(0x0010),
};
static uint16_t vendor_handles[XIAOMI_BLE_CHANNELS];

/* Matter's service as NimBLE gets it: Matter's own definition with this file's guard in front
 * of each access callback. A vendor connection can see Matter's characteristics, and the SDK's
 * callback would take a write from it as the start of a Matter session. */
static struct ble_gatt_chr_def guarded_characteristics[MATTER_CHARACTERISTICS_MAX + 1];
static struct {
  ble_gatt_access_fn *cb;
  void *arg;
} matter_access[MATTER_CHARACTERISTICS_MAX];
static struct ble_gatt_svc_def guarded_services[2];

static int gap_event(struct ble_gap_event *event, void *arg);

static int start_matter(void) {
  int rc;
  if (state.controller_data_vendor) {
    rc = __real_ble_gap_adv_set_data(state.matter_data, state.matter_data_len);
    if (rc != 0)
      return rc;
    state.controller_data_vendor = false;
  }
  if (state.controller_rsp_vendor) {
    rc = __real_ble_gap_adv_rsp_set_data(state.matter_rsp, state.matter_rsp_len);
    if (rc != 0)
      return rc;
    state.controller_rsp_vendor = false;
  }
  rc = __real_ble_gap_adv_start(state.matter_own_addr_type, NULL, BLE_HS_FOREVER,
                                &state.matter_params, gap_event,
                                (void *)(uintptr_t)BLE_OWNER_MATTER);
  if (rc == 0)
    state.on_air = BLE_ADV_MATTER;
  return rc;
}

/* The product number: the MCU's (`ble_config set`) if it gave one, else the build's. */
static uint16_t product_id(uint16_t *version_number) {
  uint16_t product = 0, version = 0;
  ble_coordinator_port_ble_config(&product, &version);
  if (version_number != NULL)
    *version_number = version;
  return product != 0 ? product : (uint16_t)CONFIG_XIAOMI_BLE_PRODUCT_ID;
}

static int start_vendor(uint16_t itvl) {
  struct ble_gap_adv_params params;
  xiaomi_beacon_t beacon;
  uint8_t payload[XIAOMI_BEACON_MAX];
  size_t length;
  int rc;

  memset(&beacon, 0, sizeof(beacon));
  beacon.product_id = product_id(NULL);
  beacon.version = (uint8_t)CONFIG_XIAOMI_BLE_BEACON_VERSION;
  beacon.auth_mode = (uint8_t)CONFIG_XIAOMI_BLE_BEACON_AUTH_MODE;
  /* The registered bit stays clear, registered or not, as on the stock unit. */
  beacon.frame_counter = state.frame_counter;
  beacon.has_mac = true;
  beacon.has_capability = CONFIG_XIAOMI_BLE_BEACON_CAPABILITY >= 0;
  beacon.capability = (uint8_t)CONFIG_XIAOMI_BLE_BEACON_CAPABILITY;
  if (beacon.has_capability && (beacon.capability & XIAOMI_BEACON_CAPABILITY_BOND_MASK) ==
                                   XIAOMI_BEACON_CAPABILITY_BOND_MASK) {
    /* The last two bytes of the Wi-Fi station address, the last first. */
    uint8_t wifi[6];
    if (!ble_coordinator_port_wifi_mac(wifi))
      return BLE_HS_ENOADDR;
    beacon.has_wifi_mac = true;
    beacon.wifi_mac[0] = wifi[5];
    beacon.wifi_mac[1] = wifi[4];
  }
  /* The vendor's advertisement is sent from the unit's public address, which is the one the
   * beacon names: Matter's address is random and new at every start. */
  if (ble_hs_id_copy_addr(BLE_ADDR_PUBLIC, beacon.mac, NULL) != 0)
    return BLE_HS_ENOADDR;
  length = xiaomi_beacon_build(&beacon, payload);
  if (length == 0)
    return BLE_HS_EINVAL;
  if (state.matter_rsp_len != 0 && !state.controller_rsp_vendor) {
    rc = __real_ble_gap_adv_rsp_set_data(payload, 0);
    if (rc != 0)
      return rc;
    state.controller_rsp_vendor = true;
  }
  state.controller_data_vendor = true;
  rc = __real_ble_gap_adv_set_data(payload, (int)length);
  if (rc != 0)
    return rc;
  memset(&params, 0, sizeof(params));
  params.conn_mode = BLE_GAP_CONN_MODE_UND;
  params.disc_mode = BLE_GAP_DISC_MODE_GEN;
  params.itvl_min = itvl;
  params.itvl_max = itvl;
  rc = __real_ble_gap_adv_start(BLE_OWN_ADDR_PUBLIC, NULL, BLE_HS_FOREVER, &params, gap_event,
                                (void *)(uintptr_t)BLE_OWNER_VENDOR);
  if (rc == 0) {
    state.on_air = BLE_ADV_VENDOR;
    state.on_air_itvl = itvl;
    state.frame_counter++;
  }
  return rc;
}

/* Carries out what the rule says for the present inputs. Returns the result of starting
 * Matter's advertisement when that was tried in this call, 0 otherwise. Called locked. */
static int drive(bool restart_matter) {
  ble_adv_inputs_t in;
  ble_adv_decision_t decision = {BLE_ADV_NOBODY, 0, 0, false, false};
  int rc;

  for (;;) {
    if (!ble_hs_synced()) {
      arm(RETRY_MS);
      return 0;
    }
    in.matter = ble_adv_classify_matter(state.matter_active, state.matter_params.itvl_min,
                                        CONFIG_BLE_FAST_ADVERTISING_INTERVAL_MAX);
    in.matter_itvl_max = state.matter_params.itvl_max;
    in.matter_since_ms = state.matter_since_ms;
    in.matter_connections = ble_router_count(&state.router, BLE_OWNER_MATTER);
    in.vendor_connections = ble_router_count(&state.router, BLE_OWNER_VENDOR);
    in.contested_connections = ble_router_count(&state.router, BLE_OWNER_CONTESTED);
    in.contested_since_ms = state.router.contested_ms;
    in.vendor_authorised = state.router.authorised;
    in.vendor_connected_ms = state.router.vendor_connected_ms;
    in.vendor = effective_offer();
    in.now_ms = ble_coordinator_port_now_ms();
    decision = ble_adv_arbitrate(&in);

    if (decision.close_vendor && state.router.vendor_conn != BLE_ROUTER_NO_CONNECTION) {
      /* Nothing stays authorised while the link goes down. */
      ble_router_revoke_vendor(&state.router);
      (void)ble_gap_terminate(state.router.vendor_conn, BLE_ERR_REM_USER_CONN_TERM);
    }
    if (decision.close_contested) {
      /* It never touched an attribute of either stack. Its entry goes with its event. */
      uint16_t conn = ble_router_find(&state.router, BLE_OWNER_CONTESTED);
      if (conn != BLE_ROUTER_NO_CONNECTION)
        (void)ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
    }

    if (decision.owner == state.on_air &&
        !(decision.owner == BLE_ADV_VENDOR && decision.itvl != state.on_air_itvl) &&
        !(decision.owner == BLE_ADV_MATTER && restart_matter))
      break;
    if (state.on_air != BLE_ADV_NOBODY) {
      rc = __real_ble_gap_adv_stop();
      if (rc != 0 && rc != BLE_HS_EALREADY) {
        /* Refused, for whatever reason: nothing else is started. The retry decides, or the
         * event of a connection made from the advertisement that is still on air. */
        arm(RETRY_MS);
        return 0;
      }
      state.stopped = state.on_air;
      state.stopped_ms = in.now_ms;
      state.on_air = BLE_ADV_NOBODY;
    }
    if (decision.owner == BLE_ADV_MATTER) {
      rc = start_matter();
      if (rc != 0) {
        arm(RETRY_MS);
        return rc;
      }
    } else if (decision.owner == BLE_ADV_VENDOR && start_vendor(decision.itvl) != 0) {
      /* The vendor's side must never cost Matter its turn: it is off until the next start. */
      state.vendor_failed = true;
      restart_matter = false;
      continue;
    }
    break;
  }
  /* A Wi-Fi set-up's status goes out on the same timer. */
  if (state.provisioning && (decision.hold_ms == 0 || decision.hold_ms > STATUS_MS))
    decision.hold_ms = STATUS_MS;
  /* The MCU's product number has no event of its own: it is looked for on the same timer. */
  if (waiting_for_product() && (decision.hold_ms == 0 || decision.hold_ms > RETRY_MS))
    decision.hold_ms = RETRY_MS;
  if (decision.hold_ms != 0)
    arm(decision.hold_ms);
  else
    ble_coordinator_port_disarm();
  return 0;
}

void ble_coordinator_timer(void) {
  uint16_t conn;
  uint8_t status = XIAOMI_BLE_NET_STATUS_IDLE;
  bool notify = false;

  if (!state.engaged)
    return;
  ble_coordinator_port_lock();
  /* The set-up's status, once a second, to the session that asked for it while it lasts. */
  conn = state.router.vendor_conn;
  if (state.provisioning && (conn == BLE_ROUTER_NO_CONNECTION || !state.router.session_open ||
                             state.router.generation != state.provisioning_gen))
    state.provisioning = false;
  if (state.provisioning && ble_coordinator_port_now_ms() - state.status_ms >= STATUS_MS) {
    state.status_ms = ble_coordinator_port_now_ms();
    status = ble_coordinator_port_provision_status();
    notify = status != XIAOMI_BLE_NET_STATUS_IDLE &&
             ble_router_can_notify(&state.router, conn, state.provisioning_gen, XIAOMI_BLE_CH_WIFI);
  }
  (void)drive(false);
  ble_coordinator_port_unlock();
  if (notify) {
    struct os_mbuf *om = ble_hs_mbuf_from_flat(&status, 1);
    if (om != NULL)
      (void)ble_gatts_notify_custom(conn, vendor_handles[XIAOMI_BLE_CH_WIFI], om);
  }
}

void ble_coordinator_set_vendor_offer(ble_vendor_offer_t offer) {
  requested_offer = (uint8_t)offer;
  if (!state.engaged)
    return;
  ble_coordinator_port_lock();
  arm(SETTLE_MS);
  ble_coordinator_port_unlock();
}

void ble_coordinator_set_vendor_token(const uint8_t *token) {
  requested_token_present = token != NULL;
  if (token != NULL)
    memcpy(requested_token, token, sizeof(requested_token));
  __atomic_store_n(&token_changed, true, __ATOMIC_RELEASE);
}

bool ble_coordinator_release(void) {
  bool released = true;

  if (!state.engaged) {
    /* Before the host ever ran (docs/SERVICE_LIFECYCLE.md, step 2): nothing to take off the air,
     * and nothing is engaged afterwards either. */
    state.released = true;
    return true;
  }
  ble_coordinator_port_lock();
  if (ble_router_count(&state.router, BLE_OWNER_MATTER) != 0 ||
      ble_router_count(&state.router, BLE_OWNER_VENDOR) != 0 ||
      ble_router_count(&state.router, BLE_OWNER_CONTESTED) != 0 || state.provisioning) {
    released = false;
  } else {
    if (state.on_air == BLE_ADV_VENDOR) {
      int rc = __real_ble_gap_adv_stop();
      released = rc == 0 || rc == BLE_HS_EALREADY;
    }
    if (released) {
      state.on_air = BLE_ADV_NOBODY;
      ble_coordinator_port_disarm();
      state.engaged = false;
      state.released = true;
    }
  }
  ble_coordinator_port_unlock();
  return released;
}

void ble_coordinator_status(ble_coordinator_status_t *out) {
  memset(out, 0, sizeof(*out));
  if (!state.engaged)
    return;
  ble_coordinator_port_lock();
  out->engaged = true;
  out->on_air = (ble_adv_owner_t)state.on_air;
  out->vendor_offer = effective_offer();
  out->matter_connections = ble_router_count(&state.router, BLE_OWNER_MATTER);
  out->vendor_connections = ble_router_count(&state.router, BLE_OWNER_VENDOR);
  out->vendor_authorised = state.router.authorised;
  out->vendor_generation = state.router.generation;
  out->refused = state.router.refused;
  ble_coordinator_port_unlock();
}

/* Tells Matter of a connection it has not heard of: one whose owner was unknown when it was
 * made and that has now touched one of Matter's attributes. Called unlocked. */
static void introduce_to_matter(uint16_t conn_handle) {
  struct ble_gap_event event;
  ble_gap_event_fn *matter_cb;
  void *matter_cb_arg;

  ble_coordinator_port_lock();
  matter_cb = state.matter_cb;
  matter_cb_arg = state.matter_cb_arg;
  ble_coordinator_port_unlock();
  memset(&event, 0, sizeof(event));
  event.type = BLE_GAP_EVENT_CONNECT;
  event.connect.status = 0;
  event.connect.conn_handle = conn_handle;
  if (matter_cb != NULL)
    (void)matter_cb(&event, matter_cb_arg);
}

/* May an attribute of this stack be touched over this connection (ble_router_admits)? A
 * connection of unknown owner that becomes Matter's here is first made known to Matter, as
 * every Matter connection is before its first write. Called unlocked. */
static bool admit(uint16_t conn_handle, ble_owner_t attribute_owner) {
  ble_owner_t before;
  bool admitted;

  ble_coordinator_port_lock();
  before = ble_router_owner(&state.router, conn_handle);
  admitted =
      ble_router_admits(&state.router, conn_handle, attribute_owner, ble_coordinator_port_now_ms());
  ble_coordinator_port_unlock();
  if (admitted && before == BLE_OWNER_CONTESTED) {
    if (attribute_owner == BLE_OWNER_MATTER)
      introduce_to_matter(conn_handle);
    ble_coordinator_port_lock();
    (void)drive(false);
    ble_coordinator_port_unlock();
  }
  return admitted;
}

/* The connection an event is about, for the events that are routed by connection. */
static uint16_t event_connection(const struct ble_gap_event *event) {
  switch (event->type) {
  case BLE_GAP_EVENT_DISCONNECT:
    return event->disconnect.conn.conn_handle;
  case BLE_GAP_EVENT_SUBSCRIBE:
    return event->subscribe.conn_handle;
  case BLE_GAP_EVENT_NOTIFY_TX:
    return event->notify_tx.conn_handle;
  case BLE_GAP_EVENT_MTU:
    return event->mtu.conn_handle;
  default:
    return BLE_ROUTER_NO_CONNECTION;
  }
}

/* Whose attribute this handle is: one of the two services' characteristics, or nobody's. */
static ble_owner_t owner_of_attribute(uint16_t attr_handle) {
  for (uint8_t channel = 0; channel < XIAOMI_BLE_CHANNELS; channel++)
    if (attr_handle == vendor_handles[channel])
      return BLE_OWNER_VENDOR;
  for (size_t i = 0; i < MATTER_CHARACTERISTICS_MAX; i++)
    if (guarded_characteristics[i].val_handle != NULL &&
        attr_handle == *guarded_characteristics[i].val_handle)
      return BLE_OWNER_MATTER;
  return BLE_OWNER_NONE;
}

/* Every connection made from an advertisement this file started reports here, with the owner
 * of that advertisement as the argument. Matter's own handler gets the events of Matter's
 * connections, unchanged, and never one of a vendor connection. */
static int gap_event(struct ble_gap_event *event, void *arg) {
  ble_owner_t owner = (ble_owner_t)(uintptr_t)arg;
  ble_owner_t known;
  ble_gap_event_fn *matter_cb;
  void *matter_cb_arg;
  uint16_t conn = event_connection(event);
  uint32_t now;
  bool changed = false;
  int rc = 0;

  ble_coordinator_port_lock();
  known = ble_router_owner(&state.router, conn);
  ble_coordinator_port_unlock();
  /* A subscription is the first use of a connection of unknown owner as much as a write is. */
  if (known == BLE_OWNER_CONTESTED && event->type == BLE_GAP_EVENT_SUBSCRIBE &&
      owner_of_attribute(event->subscribe.attr_handle) != BLE_OWNER_NONE)
    (void)admit(conn, owner_of_attribute(event->subscribe.attr_handle));

  ble_coordinator_port_lock();
  now = ble_coordinator_port_now_ms();
  /* A connection whose owner was settled by its first use is that owner's from then on,
   * whatever advertisement NimBLE believed it had answered. */
  known = ble_router_owner(&state.router, conn);
  if (known != BLE_OWNER_NONE)
    owner = known;
  switch (event->type) {
  case BLE_GAP_EVENT_CONNECT:
    /* The controller stops advertising when it accepts a connection. */
    if (event->connect.status == 0 && state.stopped != BLE_ADV_NOBODY &&
        now - state.stopped_ms < AMBIGUOUS_MS) {
      /* An advertisement was stopped a moment ago and another started: the controller may
       * have accepted this connection before that, and may be advertising still, although
       * NimBLE now holds the advertisement to be over. */
      (void)__real_ble_gap_adv_stop();
      /* If the two were not the same stack's, nobody is told until the connection shows
       * whose it is. */
      if (state.stopped != state.on_air)
        owner = BLE_OWNER_CONTESTED;
    }
    if (owner == BLE_OWNER_MATTER)
      state.matter_active = false;
    state.on_air = BLE_ADV_NOBODY;
    if (event->connect.status == 0 &&
        !ble_router_connected(&state.router, event->connect.conn_handle, owner, now) &&
        owner != BLE_OWNER_MATTER)
      (void)ble_gap_terminate(event->connect.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
    changed = true;
    break;
  case BLE_GAP_EVENT_DISCONNECT:
    (void)ble_router_disconnected(&state.router, conn);
    changed = true;
    break;
  case BLE_GAP_EVENT_ADV_COMPLETE:
    state.on_air = BLE_ADV_NOBODY;
    if (owner == BLE_OWNER_MATTER)
      state.matter_active = false;
    changed = true;
    break;
  case BLE_GAP_EVENT_SUBSCRIBE:
    if (owner == BLE_OWNER_VENDOR)
      for (uint8_t channel = 0; channel < XIAOMI_BLE_CHANNELS; channel++)
        if (event->subscribe.attr_handle == vendor_handles[channel])
          ble_router_subscribed(&state.router, conn, channel, event->subscribe.cur_notify != 0);
    break;
  default:
    break;
  }
  matter_cb = state.matter_cb;
  matter_cb_arg = state.matter_cb_arg;
  ble_coordinator_port_unlock();

  if (owner == BLE_OWNER_MATTER && matter_cb != NULL)
    rc = matter_cb(event, matter_cb_arg);

  if (changed) {
    ble_coordinator_port_lock();
    if (event->type == BLE_GAP_EVENT_CONNECT)
      (void)drive(false);
    else
      arm(SETTLE_MS);
    ble_coordinator_port_unlock();
  }
  return rc;
}

/* The vendor's characteristics, over the vendor's connection only. The writes go to the session
 * (xiaomi_ble_session.c) through the router; the notification a write is answered with is sent
 * on the token characteristic, if the phone subscribed to it in this session. */
static int vendor_access(uint16_t conn_handle, uint16_t attr_handle,
                         struct ble_gatt_access_ctxt *ctxt, void *arg) {
  uint8_t value[XIAOMI_BLE_WRITE_MAX];
  uint8_t answer[XIAOMI_BLE_TOKEN_SIZE];
  uint8_t address[6];
  uint16_t length = 0, version_number = 0, answer_conn = BLE_ROUTER_NO_CONNECTION;
  uint32_t answer_generation = 0;
  size_t answer_length = 0;
  uint8_t channel = (uint8_t)(uintptr_t)arg;
  xiaomi_ble_write_t result;
  bool write = ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR;
  bool admitted, notify = false;
  uint16_t product;
  xiaomi_ble_net_action_t action;
  uint8_t token[XIAOMI_BLE_TOKEN_SIZE];

  (void)attr_handle;
  admitted = admit(conn_handle, BLE_OWNER_VENDOR);
  if (!admitted)
    return write ? BLE_ATT_ERR_WRITE_NOT_PERMITTED : BLE_ATT_ERR_READ_NOT_PERMITTED;
  if (!write) {
    size_t size = 0;
    if (channel == XIAOMI_BLE_CH_VERSION) {
      ble_coordinator_port_lock();
      size = xiaomi_ble_session_version(&state.session, value);
      ble_coordinator_port_unlock();
    } else if (channel != XIAOMI_BLE_CH_PRODUCT)
      return BLE_ATT_ERR_READ_NOT_PERMITTED;
    /* The product characteristic reads empty, as on the stock unit. */
    return size == 0 || os_mbuf_append(ctxt->om, value, (uint16_t)size) == 0
               ? 0
               : BLE_ATT_ERR_INSUFFICIENT_RES;
  }
  if (OS_MBUF_PKTLEN(ctxt->om) > sizeof(value) ||
      ble_hs_mbuf_to_flat(ctxt->om, value, sizeof(value), &length) != 0)
    return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
  /* What the exchange is judged with: the public address, least significant byte first, and
   * the product and version numbers. */
  product = product_id(&version_number);
  if (ble_hs_id_copy_addr(BLE_ADDR_PUBLIC, address, NULL) != 0)
    return BLE_ATT_ERR_UNLIKELY;
  ble_coordinator_port_lock();
  /* The session takes the token of the committed enrollment, if it changed. */
  if (__atomic_load_n(&token_changed, __ATOMIC_ACQUIRE)) {
    token_changed = false;
    xiaomi_ble_session_set_token(&state.session, requested_token_present ? requested_token : NULL);
  }
  memcpy(state.session.config.address, address, sizeof(address));
  state.session.config.product_id = product;
  state.session.config.version_number = version_number;
  state.session.config.firmware_version = ble_coordinator_port_firmware_version();
  /* A registration is admitted only while the unit has none in its enrollment. */
  state.session.config.pairing_open = effective_offer() == BLE_VENDOR_UNPROVISIONED;
  result = ble_router_vendor_write(&state.router, conn_handle, channel, value, length);
  /* A candidate counts only from an authorised session: with the registration it holds. */
  action = xiaomi_ble_session_take_action(&state.session, &candidate);
  if (action == XIAOMI_BLE_NET_APPLIED && result == XIAOMI_BLE_WRITE_ACCEPTED &&
      state.router.authorised) {
    memcpy(token, state.session.auth.saved, sizeof(token));
    state.provisioning = true;
    state.provisioning_gen = state.router.generation;
    state.status_ms = ble_coordinator_port_now_ms() - STATUS_MS;
    arm(1);
  } else if (action == XIAOMI_BLE_NET_APPLIED) {
    action = XIAOMI_BLE_NET_NOTHING;
  }
  if (xiaomi_ble_session_take_notification(&state.session, &answer_conn, &answer_generation, answer,
                                           &answer_length))
    notify =
        ble_router_can_notify(&state.router, answer_conn, answer_generation, XIAOMI_BLE_CH_TOKEN);
  ble_coordinator_port_unlock();
  if (notify) {
    struct os_mbuf *om = ble_hs_mbuf_from_flat(answer, (uint16_t)answer_length);
    if (om != NULL)
      (void)ble_gatts_notify_custom(answer_conn, vendor_handles[XIAOMI_BLE_CH_TOKEN], om);
  }
  /* Outside the lock: the broker runs on its own task and only queues the request here. */
  if (action == XIAOMI_BLE_NET_APPLIED)
    ble_coordinator_port_provision(&candidate, token);
  else if (action == XIAOMI_BLE_NET_CANCELLED)
    ble_coordinator_port_provision_cancel();
  switch (result) {
  case XIAOMI_BLE_WRITE_ACCEPTED:
  case XIAOMI_BLE_WRITE_FAILED: /* the answer says so */
    return 0;
  case XIAOMI_BLE_WRITE_BAD_LENGTH:
    return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
  case XIAOMI_BLE_WRITE_NOT_OWNER:
  case XIAOMI_BLE_WRITE_BAD_CHANNEL:
    return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
  default:
    return BLE_ATT_ERR_INSUFFICIENT_AUTHEN;
  }
}

/* As the stock unit has them: token and Wi-Fi written with a response and notified, product
 * and version read, control written with a response. */
static const struct ble_gatt_chr_def vendor_characteristics[] = {
    {.uuid = &vendor_chr_uuids[XIAOMI_BLE_CH_TOKEN].u,
     .access_cb = vendor_access,
     .arg = (void *)(uintptr_t)XIAOMI_BLE_CH_TOKEN,
     .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_NOTIFY,
     .val_handle = &vendor_handles[XIAOMI_BLE_CH_TOKEN]},
    {.uuid = &vendor_chr_uuids[XIAOMI_BLE_CH_PRODUCT].u,
     .access_cb = vendor_access,
     .arg = (void *)(uintptr_t)XIAOMI_BLE_CH_PRODUCT,
     .flags = BLE_GATT_CHR_F_READ,
     .val_handle = &vendor_handles[XIAOMI_BLE_CH_PRODUCT]},
    {.uuid = &vendor_chr_uuids[XIAOMI_BLE_CH_VERSION].u,
     .access_cb = vendor_access,
     .arg = (void *)(uintptr_t)XIAOMI_BLE_CH_VERSION,
     .flags = BLE_GATT_CHR_F_READ,
     .val_handle = &vendor_handles[XIAOMI_BLE_CH_VERSION]},
    {.uuid = &vendor_chr_uuids[XIAOMI_BLE_CH_WIFI].u,
     .access_cb = vendor_access,
     .arg = (void *)(uintptr_t)XIAOMI_BLE_CH_WIFI,
     .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_NOTIFY,
     .val_handle = &vendor_handles[XIAOMI_BLE_CH_WIFI]},
    {.uuid = &vendor_chr_uuids[XIAOMI_BLE_CH_CONTROL].u,
     .access_cb = vendor_access,
     .arg = (void *)(uintptr_t)XIAOMI_BLE_CH_CONTROL,
     .flags = BLE_GATT_CHR_F_WRITE,
     .val_handle = &vendor_handles[XIAOMI_BLE_CH_CONTROL]},
    {0}};
static const struct ble_gatt_svc_def vendor_services[] = {
    {.type = BLE_GATT_SVC_TYPE_PRIMARY,
     .uuid = &vendor_service_uuid.u,
     .characteristics = vendor_characteristics},
    {0}};

static int matter_guard(uint16_t conn_handle, uint16_t attr_handle,
                        struct ble_gatt_access_ctxt *ctxt, void *arg) {
  uintptr_t index = (uintptr_t)arg;
  bool admitted;

  admitted = admit(conn_handle, BLE_OWNER_MATTER);
  if (!admitted)
    return ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR || ctxt->op == BLE_GATT_ACCESS_OP_WRITE_DSC
               ? BLE_ATT_ERR_WRITE_NOT_PERMITTED
               : BLE_ATT_ERR_READ_NOT_PERMITTED;
  return matter_access[index].cb(conn_handle, attr_handle, ctxt, matter_access[index].arg);
}

/* True when Matter's service was copied behind the guard and the platform side is ready. */
static bool engage(const struct ble_gatt_svc_def *matter) {
  size_t count = 0;

  if (matter->characteristics == NULL)
    return false;
  while (matter->characteristics[count].uuid != NULL)
    if (++count > MATTER_CHARACTERISTICS_MAX)
      return false;
  for (size_t i = 0; i < count; i++)
    if (matter->characteristics[i].access_cb == NULL)
      return false;
  if (!ble_coordinator_port_init() || ble_gatts_count_cfg(vendor_services) != 0)
    return false;
  memset(guarded_characteristics, 0, sizeof(guarded_characteristics));
  for (size_t i = 0; i < count; i++) {
    guarded_characteristics[i] = matter->characteristics[i];
    matter_access[i].cb = matter->characteristics[i].access_cb;
    matter_access[i].arg = matter->characteristics[i].arg;
    guarded_characteristics[i].access_cb = matter_guard;
    guarded_characteristics[i].arg = (void *)(uintptr_t)i;
  }
  memset(guarded_services, 0, sizeof(guarded_services));
  guarded_services[0] = *matter;
  guarded_services[0].characteristics = guarded_characteristics;
  xiaomi_ble_session_init(&state.session, ble_coordinator_port_random);
  state.provider = xiaomi_ble_session_provider(&state.session);
  ble_router_init(&state.router, &state.provider);
  return true;
}

int __wrap_ble_gatts_add_svcs(const struct ble_gatt_svc_def *svcs) {
  int rc;

  /* Matter's registration: its one service, alone in the list. Anything else passes. */
  if (state.engaged || state.released || svcs == NULL || svcs[0].type == 0 ||
      svcs[0].uuid == NULL || ble_uuid_u16(svcs[0].uuid) != MATTER_SERVICE_UUID ||
      svcs[1].type != 0 || !engage(&svcs[0]))
    return __real_ble_gatts_add_svcs(svcs);
  /* Matter's service first, so that its attribute handles are the ones it has without this. */
  rc = __real_ble_gatts_add_svcs(guarded_services);
  if (rc != 0)
    return rc;
  if (__real_ble_gatts_add_svcs(vendor_services) != 0)
    state.vendor_failed = true;
  state.engaged = true;
  arm(RETRY_MS);
  return 0;
}

int __wrap_ble_gap_adv_active(void) {
  int active;

  if (!state.engaged)
    return __real_ble_gap_adv_active();
  ble_coordinator_port_lock();
  active = state.matter_active ? 1 : 0;
  ble_coordinator_port_unlock();
  return active;
}

int __wrap_ble_gap_adv_set_data(const uint8_t *data, int data_len) {
  int rc = 0;

  if (!state.engaged || data == NULL || data_len < 0 || data_len > ADV_DATA_MAX)
    return __real_ble_gap_adv_set_data(data, data_len);
  ble_coordinator_port_lock();
  memcpy(state.matter_data, data, (size_t)data_len);
  state.matter_data_len = (uint8_t)data_len;
  if (state.on_air != BLE_ADV_VENDOR) {
    rc = __real_ble_gap_adv_set_data(data, data_len);
    state.controller_data_vendor = false;
  }
  ble_coordinator_port_unlock();
  return rc;
}

int __wrap_ble_gap_adv_rsp_set_data(const uint8_t *data, int data_len) {
  int rc = 0;

  if (!state.engaged || data == NULL || data_len < 0 || data_len > ADV_DATA_MAX)
    return __real_ble_gap_adv_rsp_set_data(data, data_len);
  ble_coordinator_port_lock();
  memcpy(state.matter_rsp, data, (size_t)data_len);
  state.matter_rsp_len = (uint8_t)data_len;
  if (state.on_air != BLE_ADV_VENDOR) {
    rc = __real_ble_gap_adv_rsp_set_data(data, data_len);
    state.controller_rsp_vendor = false;
  }
  ble_coordinator_port_unlock();
  return rc;
}

int __wrap_ble_gap_adv_stop(void) {
  int rc;

  if (!state.engaged)
    return __real_ble_gap_adv_stop();
  ble_coordinator_port_lock();
  rc = state.matter_active ? 0 : BLE_HS_EALREADY;
  state.matter_active = false;
  if (state.on_air == BLE_ADV_MATTER) {
    rc = __real_ble_gap_adv_stop();
    if (rc == 0 || rc == BLE_HS_EALREADY) {
      state.stopped = BLE_ADV_MATTER;
      state.stopped_ms = ble_coordinator_port_now_ms();
      state.on_air = BLE_ADV_NOBODY;
    }
  }
  arm(SETTLE_MS);
  ble_coordinator_port_unlock();
  return rc;
}

int __wrap_ble_gap_adv_start(uint8_t own_addr_type, const ble_addr_t *direct_addr,
                             int32_t duration_ms, const struct ble_gap_adv_params *adv_params,
                             ble_gap_event_fn *cb, void *cb_arg) {
  int rc;

  if (!state.engaged || !ble_hs_synced())
    return __real_ble_gap_adv_start(own_addr_type, direct_addr, duration_ms, adv_params, cb,
                                    cb_arg);
  /* Matter advertises undirected and without a time limit; nothing else is carried out. */
  if (direct_addr != NULL || duration_ms != BLE_HS_FOREVER || adv_params == NULL)
    return BLE_HS_ENOTSUP;
  ble_coordinator_port_lock();
  state.matter_own_addr_type = own_addr_type;
  state.matter_params = *adv_params;
  state.matter_cb = cb;
  state.matter_cb_arg = cb_arg;
  state.matter_since_ms = ble_coordinator_port_now_ms();
  state.matter_active = true;
  /* Matter asked now: the rule gives it the air now, whatever the vendor was doing. */
  rc = drive(true);
  if (rc != 0)
    state.matter_active = false;
  ble_coordinator_port_unlock();
  return rc;
}
