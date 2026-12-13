/* The coordinator (main/ble_coordinator.c) on a host fixture: a stand-in for NimBLE's host and
 * controller, a model of how the Matter SDK's BLE manager advertises, registers its service and
 * handles its events, and phones that connect to whatever is on air. The coordinator itself is
 * the unit's source, compiled into this file so that every test starts from its initial state.
 *
 * The product number, the frame-control fields and the capability byte below are made up. */
#define BLE_COORDINATOR_HOST_TEST
#define CONFIG_BT_NIMBLE_MAX_CONNECTIONS 3
#define CONFIG_BLE_FAST_ADVERTISING_INTERVAL_MAX 40
static int fixture_product_id;
#define CONFIG_XIAOMI_BLE_PRODUCT_ID fixture_product_id
#define CONFIG_XIAOMI_BLE_BEACON_VERSION 5
#define CONFIG_XIAOMI_BLE_BEACON_AUTH_MODE 2
static int fixture_capability;
#define CONFIG_XIAOMI_BLE_BEACON_CAPABILITY fixture_capability

#include "../main/ble_coordinator.c"

#include <assert.h>
#include <stdio.h>

/* ---- The stand-in for NimBLE ---- */

typedef struct {
  char op; /* D: advertisement data, R: scan response, S: start, P: stop, T: terminate */
  uint8_t data[ADV_DATA_MAX];
  int length;
  uint8_t own_addr_type;
  struct ble_gap_adv_params params;
  uint16_t conn;
} op_t;
static op_t ops[1 << 16];
static size_t op_count;

static struct {
  bool synced, advertising;
  bool host_active;     /* what NimBLE believes: an advertisement it started is in force */
  bool unknown_to_host; /* advertising, while NimBLE believes it is not */
  uint8_t data[ADV_DATA_MAX], rsp[ADV_DATA_MAX];
  int data_length, rsp_length;
  uint8_t own_addr_type;
  struct ble_gap_adv_params params;
  ble_gap_event_fn *cb;
  void *cb_arg;
  int stop_fails, start_fails, set_data_fails, address_fails;
  int add_fails_in; /* the registration that fails, counted from 1; 0: none */
  unsigned count_cfg;
} controller;

#define CONNECTIONS 8
static struct {
  bool up;
  ble_gap_event_fn *cb;
  void *cb_arg;
} links[CONNECTIONS];

#define SERVICES 8
static const struct ble_gatt_svc_def *registered[SERVICES];
static size_t registered_count;
static uint16_t next_handle;

static op_t *record(char op) {
  assert(op_count < sizeof(ops) / sizeof(ops[0]));
  op_t *entry = &ops[op_count++];
  memset(entry, 0, sizeof(*entry));
  entry->op = op;
  return entry;
}

int __real_ble_gap_adv_set_data(const uint8_t *data, int data_len) {
  op_t *entry = record('D');
  if (data_len < 0 || data_len > ADV_DATA_MAX || (data == NULL && data_len != 0))
    return BLE_HS_EINVAL;
  if (controller.set_data_fails > 0 && controller.set_data_fails-- > 0)
    return BLE_HS_ERR_HCI_BASE + BLE_ERR_CMD_DISALLOWED;
  memset(controller.data, 0, sizeof(controller.data));
  if (data_len)
    memcpy(controller.data, data, (size_t)data_len);
  controller.data_length = data_len;
  memcpy(entry->data, controller.data, sizeof(entry->data));
  entry->length = data_len;
  return 0;
}

int __real_ble_gap_adv_rsp_set_data(const uint8_t *data, int data_len) {
  op_t *entry = record('R');
  if (data_len < 0 || data_len > ADV_DATA_MAX || data == NULL)
    return BLE_HS_EINVAL;
  memset(controller.rsp, 0, sizeof(controller.rsp));
  memcpy(controller.rsp, data, (size_t)data_len);
  controller.rsp_length = data_len;
  memcpy(entry->data, controller.rsp, sizeof(entry->data));
  entry->length = data_len;
  return 0;
}

int __real_ble_gap_adv_start(uint8_t own_addr_type, const ble_addr_t *direct_addr,
                             int32_t duration_ms, const struct ble_gap_adv_params *adv_params,
                             ble_gap_event_fn *cb, void *cb_arg) {
  op_t *entry = record('S');
  assert(direct_addr == NULL && duration_ms == BLE_HS_FOREVER);
  entry->own_addr_type = own_addr_type;
  entry->params = *adv_params;
  if (!controller.synced)
    return BLE_HS_ERR_HCI_BASE + BLE_ERR_CMD_DISALLOWED;
  if (controller.start_fails > 0 && controller.start_fails-- > 0)
    return BLE_HS_ERR_HCI_BASE + BLE_ERR_CMD_DISALLOWED;
  if (controller.host_active)
    return BLE_HS_EALREADY;
  assert(!controller.unknown_to_host && !controller.advertising);
  controller.advertising = controller.host_active = true;
  controller.own_addr_type = own_addr_type;
  controller.params = *adv_params;
  controller.cb = cb;
  controller.cb_arg = cb_arg;
  return 0;
}

int __real_ble_gap_adv_stop(void) {
  bool was = controller.host_active;
  (void)record('P');
  if (controller.stop_fails > 0 && controller.stop_fails-- > 0)
    return BLE_HS_ERR_HCI_BASE + BLE_ERR_CMD_DISALLOWED;
  controller.advertising = controller.host_active = controller.unknown_to_host = false;
  return was ? 0 : BLE_HS_EALREADY;
}

int __real_ble_gap_adv_active(void) { return controller.host_active; }

int ble_gap_terminate(uint16_t conn_handle, uint8_t hci_reason) {
  assert(hci_reason == BLE_ERR_REM_USER_CONN_TERM);
  record('T')->conn = conn_handle;
  return conn_handle < CONNECTIONS && links[conn_handle].up ? 0 : BLE_HS_EALREADY;
}

int ble_hs_id_copy_addr(uint8_t id_addr_type, uint8_t *out_id_addr, int *out_is_nrpa) {
  static const uint8_t address[6] = {0xa6, 0xa5, 0xa4, 0xa3, 0xa2, 0xa1};
  assert(id_addr_type == BLE_ADDR_PUBLIC && out_is_nrpa == NULL);
  if (controller.address_fails)
    return BLE_HS_ENOADDR;
  memcpy(out_id_addr, address, sizeof(address));
  return 0;
}

int ble_hs_synced(void) { return controller.synced; }

uint16_t ble_uuid_u16(const ble_uuid_t *uuid) {
  return uuid->type == BLE_UUID_TYPE_16 ? ((const ble_uuid16_t *)uuid)->value : 0;
}

int ble_hs_mbuf_to_flat(const struct os_mbuf *om, void *flat, uint16_t max_len,
                        uint16_t *out_copy_len) {
  if (om->length > max_len)
    return BLE_HS_EINVAL;
  memcpy(flat, om->data, om->length);
  *out_copy_len = om->length;
  return 0;
}

int os_mbuf_append(struct os_mbuf *om, const void *data, uint16_t len) {
  if (om->length + len > sizeof(om->storage))
    return BLE_HS_ENOMEM;
  memcpy(om->storage + om->length, data, len);
  om->length = (uint16_t)(om->length + len);
  om->data = om->storage;
  return 0;
}

/* What the unit notified, as the phones see it. */
static struct {
  struct os_mbuf mbuf;
  bool mbuf_fails;
  unsigned count;
  uint16_t conn, handle;
  uint8_t data[32];
  uint16_t length;
} notified;

struct os_mbuf *ble_hs_mbuf_from_flat(const void *buf, uint16_t len) {
  if (notified.mbuf_fails)
    return NULL;
  memset(&notified.mbuf, 0, sizeof(notified.mbuf));
  assert(os_mbuf_append(&notified.mbuf, buf, len) == 0);
  return &notified.mbuf;
}

int ble_gatts_notify_custom(uint16_t conn_handle, uint16_t att_handle, struct os_mbuf *om) {
  assert(om == &notified.mbuf);
  notified.count++;
  notified.conn = conn_handle;
  notified.handle = att_handle;
  notified.length = om->length;
  memcpy(notified.data, om->data, om->length);
  return 0;
}

int ble_gatts_count_cfg(const struct ble_gatt_svc_def *defs) {
  (void)defs;
  controller.count_cfg++;
  return 0;
}

/* Handles as NimBLE assigns them: service, then per characteristic its declaration, its value
 * and, when it notifies or indicates, its configuration descriptor. */
int __real_ble_gatts_add_svcs(const struct ble_gatt_svc_def *svcs) {
  if (svcs == NULL || (controller.add_fails_in > 0 && --controller.add_fails_in == 0))
    return BLE_HS_EINVAL;
  for (; svcs->type != 0; svcs++) {
    assert(registered_count < SERVICES);
    registered[registered_count++] = svcs;
    next_handle++;
    for (const struct ble_gatt_chr_def *chr = svcs->characteristics; chr && chr->uuid; chr++) {
      next_handle += 2;
      if (chr->val_handle)
        *chr->val_handle = next_handle;
      if (chr->flags & (BLE_GATT_CHR_F_NOTIFY | BLE_GATT_CHR_F_INDICATE))
        next_handle++;
    }
  }
  return 0;
}

/* ---- The platform side ---- */

static struct {
  int depth;
  uint32_t now;
  bool armed;
  uint32_t deadline;
  bool init_fails;
} port;

bool ble_coordinator_port_init(void) { return !port.init_fails; }
void ble_coordinator_port_lock(void) { port.depth++; }
void ble_coordinator_port_unlock(void) {
  assert(port.depth > 0);
  port.depth--;
}
uint32_t ble_coordinator_port_now_ms(void) { return port.now; }
void ble_coordinator_port_arm(uint32_t delay_ms) {
  assert(delay_ms != 0);
  port.armed = true;
  port.deadline = port.now + delay_ms;
}
void ble_coordinator_port_disarm(void) { port.armed = false; }

/* What the MCU gave (`ble_config set`), and the unit's Wi-Fi address. */
static struct {
  uint16_t product, version;
  bool wifi_fails;
  unsigned draws;
  /* The Wi-Fi broker's side of a set-up: what it was handed, and the status it reports. */
  unsigned provisions, cancels;
  xiaomi_ble_net_candidate_t candidate;
  uint8_t registration[12];
  uint8_t status;
} unit;
void ble_coordinator_port_random(void *buffer, size_t size) {
  memset(buffer, (int)(0x30 + unit.draws++), size);
}
void ble_coordinator_port_ble_config(uint16_t *product, uint16_t *version) {
  *product = unit.product;
  *version = unit.version;
}
const char *ble_coordinator_port_firmware_version(void) { return "1.4.1"; }
void ble_coordinator_port_provision(const xiaomi_ble_net_candidate_t *candidate,
                                    const uint8_t token[12]) {
  assert(port.depth == 0);
  unit.provisions++;
  unit.candidate = *candidate;
  memcpy(unit.registration, token, sizeof(unit.registration));
}
void ble_coordinator_port_provision_cancel(void) {
  assert(port.depth == 0);
  unit.cancels++;
}
uint8_t ble_coordinator_port_provision_status(void) { return unit.status; }
bool ble_coordinator_port_wifi_mac(uint8_t mac[6]) {
  static const uint8_t wifi[6] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60};
  memcpy(mac, wifi, sizeof(wifi));
  return !unit.wifi_fails;
}

/* ---- What is on air ---- */

static ble_adv_owner_t air(void) {
  assert(!controller.unknown_to_host);
  if (!controller.advertising)
    return BLE_ADV_NOBODY;
  assert(controller.cb == gap_event && controller.data[4] == 0x16);
  if (controller.data[5] == 0xf6 && controller.data[6] == 0xff) {
    /* Matter's advertisement goes out exactly as Matter gave it: address type, parameters. */
    assert(controller.cb_arg == (void *)(uintptr_t)BLE_OWNER_MATTER);
    assert(controller.own_addr_type == BLE_OWN_ADDR_RANDOM);
    assert(memcmp(&controller.params, &state.matter_params, sizeof(controller.params)) == 0);
    assert(controller.data_length == ADV_DATA_MAX);
    return BLE_ADV_MATTER;
  }
  assert(controller.data[5] == 0x95 && controller.data[6] == 0xfe);
  assert(controller.cb_arg == (void *)(uintptr_t)BLE_OWNER_VENDOR);
  assert(controller.own_addr_type == BLE_OWN_ADDR_PUBLIC);
  assert(controller.params.conn_mode == BLE_GAP_CONN_MODE_UND);
  assert(controller.params.itvl_min == controller.params.itvl_max);
  /* Flags, FE95, frame control with address and capability, the product number (the MCU's,
   * else the build's), counter, the public address, the capability; with the capability that
   * announces it, the last two bytes of the Wi-Fi address, the last first. The registered bit
   * is never set. */
  uint16_t product = unit.product != 0 ? unit.product : (uint16_t)fixture_product_id;
  bool wifi = (fixture_capability & 0x18) == 0x18;
  assert(controller.data_length == (wifi ? 21 : 19) && controller.data[7] == 0x30);
  assert(controller.data[3] == (wifi ? 0x11 : 0x0f));
  assert(controller.data[8] == 0x58 && controller.data[9] == (uint8_t)product);
  assert(controller.data[10] == (uint8_t)(product >> 8));
  assert(controller.data[12] == 0xa6 && controller.data[17] == 0xa1);
  assert(controller.data[18] == (uint8_t)fixture_capability);
  assert(!wifi || (controller.data[19] == 0x60 && controller.data[20] == 0x50));
  return BLE_ADV_VENDOR;
}

static void advance(uint32_t ms) {
  uint32_t target = port.now + ms;
  while (port.armed && (int32_t)(target - port.deadline) >= 0) {
    port.now = port.deadline;
    port.armed = false;
    ble_coordinator_timer();
  }
  port.now = target;
  assert(port.depth == 0);
}

/* Advances a millisecond at a time and returns for how long each owner was on air. */
typedef struct {
  uint32_t ms[3];
  uint32_t longest_without_matter;
} share_t;
static share_t watch(uint32_t ms) {
  share_t share = {{0, 0, 0}, 0};
  uint32_t run = 0;
  for (uint32_t i = 0; i < ms; i++) {
    ble_adv_owner_t owner = air();
    share.ms[owner]++;
    run = owner == BLE_ADV_MATTER ? 0 : run + 1;
    if (run > share.longest_without_matter)
      share.longest_without_matter = run;
    advance(1);
  }
  return share;
}

/* ---- The model of the Matter SDK's BLE manager ---- */

static struct {
  int token;
  uint16_t rx_handle, tx_handle;
  uint8_t events[256];
  uint16_t event_conn[256];
  size_t event_count;
  unsigned connections, accesses;
  bool knows[16]; /* by connection handle: Matter was told of it and not yet of its end */
  uint16_t access_conn;
  uint8_t advertisement[ADV_DATA_MAX];
  struct ble_gap_adv_params params;
} matter;

static int matter_event(struct ble_gap_event *event, void *arg) {
  assert(arg == &matter.token);
  assert(port.depth == 0); /* Matter is never called with the coordinator's lock held */
  assert(matter.event_count < sizeof(matter.events));
  matter.events[matter.event_count] = event->type;
  matter.event_conn[matter.event_count++] =
      event->type == BLE_GAP_EVENT_CONNECT      ? event->connect.conn_handle
      : event->type == BLE_GAP_EVENT_DISCONNECT ? event->disconnect.conn.conn_handle
      : event->type == BLE_GAP_EVENT_SUBSCRIBE  ? event->subscribe.conn_handle
                                                : BLE_HS_CONN_HANDLE_NONE;
  if (event->type == BLE_GAP_EVENT_CONNECT) {
    assert(!matter.knows[event->connect.conn_handle & 15]); /* told once */
    matter.knows[event->connect.conn_handle & 15] = true;
    matter.connections++;
  }
  if (event->type == BLE_GAP_EVENT_DISCONNECT) {
    /* Never the end of a connection Matter was not told of. */
    assert(matter.knows[event->disconnect.conn.conn_handle & 15]);
    matter.knows[event->disconnect.conn.conn_handle & 15] = false;
    matter.connections--;
  }
  return 7; /* whatever Matter returns goes back to NimBLE */
}

static int matter_access_cb(uint16_t conn_handle, uint16_t attr_handle,
                            struct ble_gatt_access_ctxt *ctxt, void *arg) {
  assert(arg == &matter.token && port.depth == 0);
  assert(attr_handle == matter.rx_handle || attr_handle == matter.tx_handle);
  (void)ctxt;
  matter.accesses++;
  matter.access_conn = conn_handle;
  return 0;
}

static const ble_uuid16_t gap_service_uuid = BLE_UUID16_INIT(0x1800);
static const ble_uuid16_t matter_service_uuid = BLE_UUID16_INIT(0xfff6);
static const ble_uuid128_t matter_rx_uuid = {{BLE_UUID_TYPE_128}, {0x11}};
static const ble_uuid128_t matter_tx_uuid = {{BLE_UUID_TYPE_128}, {0x12}};
static const ble_uuid128_t matter_c3_uuid = {{BLE_UUID_TYPE_128}, {0x04}};
static const struct ble_gatt_svc_def gap_services[] = {
    {.type = BLE_GATT_SVC_TYPE_PRIMARY, .uuid = &gap_service_uuid.u}, {0}};
static struct ble_gatt_chr_def matter_characteristics[6];
static struct ble_gatt_svc_def matter_services[3];

static void matter_define(size_t characteristics) {
  memset(matter_characteristics, 0, sizeof(matter_characteristics));
  memset(matter_services, 0, sizeof(matter_services));
  for (size_t i = 0; i < characteristics; i++) {
    matter_characteristics[i].uuid = &matter_c3_uuid.u;
    matter_characteristics[i].access_cb = matter_access_cb;
    matter_characteristics[i].arg = &matter.token;
    matter_characteristics[i].flags = BLE_GATT_CHR_F_READ;
  }
  matter_characteristics[0].uuid = &matter_rx_uuid.u;
  matter_characteristics[0].flags = BLE_GATT_CHR_F_WRITE;
  matter_characteristics[0].val_handle = &matter.rx_handle;
  matter_characteristics[1].uuid = &matter_tx_uuid.u;
  matter_characteristics[1].flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_INDICATE;
  matter_characteristics[1].val_handle = &matter.tx_handle;
  matter_services[0].type = BLE_GATT_SVC_TYPE_PRIMARY;
  matter_services[0].uuid = &matter_service_uuid.u;
  matter_services[0].characteristics = matter_characteristics;
}

/* InitESPBleLayer: the GAP service, then Matter's own, then the host starts. */
static void matter_init(void) {
  assert(__wrap_ble_gatts_add_svcs(gap_services) == 0);
  assert(ble_gatts_count_cfg(matter_services) == 0);
  assert(__wrap_ble_gatts_add_svcs(matter_services) == 0);
  controller.synced = true;
}

/* ConfigureAdvertisingData and StartAdvertising. */
static int matter_advertise(bool fast) {
  static const uint8_t data[] = {0x02, 0x01, 0x06, 0x0b, 0x16, 0xf6, 0xff, 0x00,
                                 0x00, 0x0f, 0xf2, 0xff, 0x01, 0x80, 0x00};
  memset(matter.advertisement, 0, sizeof(matter.advertisement));
  memcpy(matter.advertisement, data, sizeof(data));
  assert(__wrap_ble_gap_adv_set_data(matter.advertisement, sizeof(matter.advertisement)) == 0);
  memset(&matter.params, 0, sizeof(matter.params));
  matter.params.disc_mode = BLE_GAP_DISC_MODE_GEN;
  matter.params.conn_mode = matter.connections ? BLE_GAP_CONN_MODE_NON : BLE_GAP_CONN_MODE_UND;
  matter.params.itvl_min = matter.params.itvl_max = fast && !matter.connections ? 40 : 800;
  if (__wrap_ble_gap_adv_active())
    assert(__wrap_ble_gap_adv_stop() == 0);
  return __wrap_ble_gap_adv_start(BLE_OWN_ADDR_RANDOM, NULL, BLE_HS_FOREVER, &matter.params,
                                  matter_event, &matter.token);
}

/* The branch of DriveBLEState that stops advertising. */
static void matter_stop(void) {
  if (__wrap_ble_gap_adv_active())
    assert(__wrap_ble_gap_adv_stop() == 0);
}

/* ---- Phones ---- */

static uint16_t phone_connects(void) {
  struct ble_gap_event event = {0};
  assert(controller.advertising && controller.params.conn_mode == BLE_GAP_CONN_MODE_UND);
  for (uint16_t handle = 1; handle < CONNECTIONS; handle++)
    if (!links[handle].up) {
      links[handle].up = true;
      links[handle].cb = controller.cb;
      links[handle].cb_arg = controller.cb_arg;
      controller.advertising = controller.host_active = false; /* it stops by itself */
      event.type = BLE_GAP_EVENT_CONNECT;
      event.connect.conn_handle = handle;
      (void)links[handle].cb(&event, links[handle].cb_arg);
      assert(port.depth == 0);
      return handle;
    }
  assert(false);
  return 0;
}

/* The controller accepts a connection and stops advertising; its event is still on its way to
 * the host, which goes on as if nothing had happened. */
static void phone_is_accepted(void) {
  assert(controller.advertising && controller.params.conn_mode == BLE_GAP_CONN_MODE_UND);
  controller.advertising = false;
}

/* NimBLE processes that event: it hands the connection to whoever advertises now, and holds
 * that advertisement to be over although the controller has started it since. */
static uint16_t phone_is_reported(void) {
  struct ble_gap_event event = {0};
  assert(controller.host_active);
  for (uint16_t handle = 1; handle < CONNECTIONS; handle++)
    if (!links[handle].up) {
      links[handle].up = true;
      links[handle].cb = controller.cb;
      links[handle].cb_arg = controller.cb_arg;
      controller.host_active = false;
      controller.unknown_to_host = controller.advertising;
      event.type = BLE_GAP_EVENT_CONNECT;
      event.connect.conn_handle = handle;
      (void)links[handle].cb(&event, links[handle].cb_arg);
      assert(port.depth == 0 && !controller.unknown_to_host);
      return handle;
    }
  assert(false);
  return 0;
}

/* Waits until this owner's advertisement has been on air long enough for a connection to be
 * its beyond doubt. */
static void wait_for(ble_adv_owner_t owner) {
  while (air() != owner)
    advance(1);
  advance(AMBIGUOUS_MS);
  assert(air() == owner);
}

static int phone_event(uint16_t handle, struct ble_gap_event *event) {
  assert(links[handle].up);
  int rc = links[handle].cb(event, links[handle].cb_arg);
  assert(port.depth == 0);
  return rc;
}

static int phone_disconnects(uint16_t handle) {
  struct ble_gap_event event = {0};
  event.type = BLE_GAP_EVENT_DISCONNECT;
  event.disconnect.conn.conn_handle = handle;
  int rc = phone_event(handle, &event);
  links[handle].up = false;
  return rc;
}

static int phone_subscribes(uint16_t handle, uint16_t attr_handle, bool notify) {
  struct ble_gap_event event = {0};
  event.type = BLE_GAP_EVENT_SUBSCRIBE;
  event.subscribe.conn_handle = handle;
  event.subscribe.attr_handle = attr_handle;
  event.subscribe.cur_notify = notify;
  return phone_event(handle, &event);
}

/* What the latest read returned. */
static struct {
  uint8_t data[32];
  uint16_t length;
} read_back;

static int phone_accesses(uint16_t handle, uint16_t attr_handle, uint8_t op, const uint8_t *data,
                          uint16_t length) {
  struct os_mbuf om = {data, length, {0}};
  struct ble_gatt_access_ctxt ctxt = {.op = op, .om = &om};
  read_back.length = 0;
  for (size_t s = 0; s < registered_count; s++)
    for (const struct ble_gatt_chr_def *chr = registered[s]->characteristics; chr && chr->uuid;
         chr++)
      if (chr->val_handle && *chr->val_handle == attr_handle) {
        ctxt.chr = chr;
        int rc = chr->access_cb(handle, attr_handle, &ctxt, chr->arg);
        assert(port.depth == 0);
        if (op == BLE_GATT_ACCESS_OP_READ_CHR) {
          read_back.length = om.length;
          if (om.length != 0)
            memcpy(read_back.data, om.data, om.length);
        }
        return rc;
      }
  assert(false);
  return -1;
}
static int phone_writes(uint16_t handle, uint16_t attr_handle, const uint8_t *data,
                        uint16_t length) {
  return phone_accesses(handle, attr_handle, BLE_GATT_ACCESS_OP_WRITE_CHR, data, length);
}
static int phone_reads(uint16_t handle, uint16_t attr_handle) {
  return phone_accesses(handle, attr_handle, BLE_GATT_ACCESS_OP_READ_CHR, NULL, 0);
}

static size_t count_ops(char op) {
  size_t count = 0;
  for (size_t i = 0; i < op_count; i++)
    count += ops[i].op == op;
  return count;
}

static void reset(void) {
  memset(&state, 0, sizeof(state));
  requested_offer = BLE_VENDOR_NOTHING;
  memset(vendor_handles, 0, sizeof(vendor_handles));
  memset(&controller, 0, sizeof(controller));
  memset(links, 0, sizeof(links));
  memset(&port, 0, sizeof(port));
  memset(&matter, 0, sizeof(matter));
  memset(&notified, 0, sizeof(notified));
  memset(&unit, 0, sizeof(unit));
  token_changed = false;
  requested_token_present = false;
  memset(requested_token, 0, sizeof(requested_token));
  registered_count = 0;
  next_handle = 0;
  op_count = 0;
  fixture_product_id = 0x1234;
  fixture_capability = 0x05;
  matter_define(2);
  port.now = 0xffff0000u; /* every scenario crosses the wrap of the millisecond clock */
}

static void start(ble_vendor_offer_t offer) {
  reset();
  ble_coordinator_set_vendor_offer(offer); /* before the host exists: only remembered */
  assert(!port.armed);
  matter_init();
  assert(state.engaged);
}

/* ---- Tests ---- */

static void registration(void) {
  ble_coordinator_status_t status;
  reset();
  /* Before Matter registers its service every redirected function is NimBLE's own. */
  controller.synced = true;
  ble_coordinator_status(&status);
  assert(!status.engaged);
  ble_coordinator_timer();
  assert(matter_advertise(true) == 0);
  assert(controller.cb == matter_event && controller.cb_arg == &matter.token);
  assert(__wrap_ble_gap_adv_active() == 1);
  matter_stop();
  assert(!controller.advertising && op_count == 3 && port.depth == 0 && !port.armed);
  assert(__wrap_ble_gap_adv_rsp_set_data(matter.advertisement, 3) == 0 &&
         controller.rsp_length == 3);

  reset();
  matter_init();
  /* The GAP service passed through; Matter's service is registered first, behind the guard,
   * with the handles it has without the coordinator; the vendor's follows. */
  assert(registered_count == 3 && registered[0] == gap_services);
  assert(registered[1] == guarded_services && registered[2] == vendor_services);
  assert(matter.rx_handle == 4 && matter.tx_handle == 6);
  assert(guarded_services[0].uuid == &matter_service_uuid.u && guarded_services[1].type == 0);
  assert(guarded_characteristics[0].uuid == &matter_rx_uuid.u);
  assert(guarded_characteristics[1].flags == (BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_INDICATE));
  assert(guarded_characteristics[2].uuid == NULL);
  /* The vendor's service: FE95 with the purifier's five characteristics. */
  assert(vendor_handles[XIAOMI_BLE_CH_TOKEN] == 10 && vendor_handles[XIAOMI_BLE_CH_PRODUCT] == 13);
  assert(vendor_handles[XIAOMI_BLE_CH_VERSION] == 15 && vendor_handles[XIAOMI_BLE_CH_WIFI] == 17);
  assert(vendor_handles[XIAOMI_BLE_CH_CONTROL] == 20 && controller.count_cfg == 2);
  assert(ble_uuid_u16(vendor_services[0].uuid) == 0xfe95 && vendor_services[1].type == 0);
  static const uint16_t uuids[] = {0x0001, 0x0002, 0x0004, 0x0005, 0x0010};
  static const ble_gatt_chr_flags flags[] = {
      BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_NOTIFY, BLE_GATT_CHR_F_READ, BLE_GATT_CHR_F_READ,
      BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_NOTIFY, BLE_GATT_CHR_F_WRITE};
  for (int i = 0; i < 5; i++)
    assert(ble_uuid_u16(vendor_characteristics[i].uuid) == uuids[i] &&
           vendor_characteristics[i].flags == flags[i]);
  assert(vendor_characteristics[5].uuid == NULL);
  ble_coordinator_status(&status);
  assert(status.engaged && status.on_air == BLE_ADV_NOBODY &&
         status.vendor_offer == BLE_VENDOR_NOTHING);
  /* A second registration of the same service passes through: the coordinator engages once. */
  assert(__wrap_ble_gatts_add_svcs(matter_services) == 0 && registered[3] == matter_services);

  /* Anything the guard cannot stand in front of leaves Matter exactly as it is. */
  for (int reason = 0; reason < 6; reason++) {
    reset();
    if (reason == 0)
      matter_define(MATTER_CHARACTERISTICS_MAX + 1);
    if (reason == 1)
      matter_characteristics[1].access_cb = NULL;
    if (reason == 2)
      port.init_fails = true;
    if (reason == 3)
      matter_services[0].characteristics = NULL;
    if (reason == 4)
      matter_services[1] = matter_services[0]; /* Matter's service is not alone */
    if (reason == 5)
      matter_services[0].uuid = &matter_rx_uuid.u;
    assert(__wrap_ble_gatts_add_svcs(matter_services) == 0);
    assert(!state.engaged && registered[0] == matter_services);
    assert(registered_count == (reason == 4 ? 2u : 1u));
    controller.synced = true;
    ble_coordinator_set_vendor_offer(BLE_VENDOR_UNPROVISIONED);
    assert(matter_advertise(true) == 0 && controller.cb == matter_event && !port.armed);
  }
  assert(__wrap_ble_gatts_add_svcs(NULL) == BLE_HS_EINVAL);
  /* With the largest service the guard holds, it engages. */
  reset();
  matter_define(MATTER_CHARACTERISTICS_MAX);
  matter_init();
  assert(state.engaged && guarded_characteristics[MATTER_CHARACTERISTICS_MAX].uuid == NULL);
  /* NimBLE refuses Matter's service: Matter gets the error, nothing is engaged. */
  reset();
  controller.add_fails_in = 1;
  assert(__wrap_ble_gatts_add_svcs(matter_services) == BLE_HS_EINVAL && !state.engaged);
  /* NimBLE refuses the vendor's service: Matter is served, the vendor side stays off. */
  reset();
  ble_coordinator_set_vendor_offer(BLE_VENDOR_UNPROVISIONED);
  controller.add_fails_in = 2;
  assert(__wrap_ble_gatts_add_svcs(matter_services) == 0);
  controller.synced = true;
  assert(state.engaged && registered_count == 1 && registered[0] == guarded_services);
  advance(RETRY_MS);
  assert(air() == BLE_ADV_NOBODY && op_count == 0);
  ble_coordinator_status(&status);
  assert(status.vendor_offer == BLE_VENDOR_NOTHING);
  assert(matter_advertise(false) == 0);
  advance(10000);
  assert(air() == BLE_ADV_MATTER && count_ops('S') == 1);
}

/* One commissioning as the SDK drives it: fast, slow, a connection, a subscription, the
 * disconnection, advertising again, the window closing. */
static void matter_scenario(void) {
  struct ble_gap_event mtu = {.type = BLE_GAP_EVENT_MTU};
  assert(matter_advertise(true) == 0);
  advance(30000);
  assert(matter_advertise(false) == 0);
  advance(45000);
  uint16_t phone = phone_connects();
  assert(__wrap_ble_gap_adv_active() == 0);
  matter_stop(); /* nothing to stop: one connection is all the SDK serves */
  assert(phone_event(phone, &mtu) == 7);
  assert(phone_subscribes(phone, matter.tx_handle, true) == 7);
  assert(phone_writes(phone, matter.rx_handle, (const uint8_t *)"\x65\x6c", 2) == 0);
  advance(20000);
  assert(phone_disconnects(phone) == 7);
  assert(matter_advertise(true) == 0);
  advance(30000);
  assert(matter_advertise(false) == 0);
  advance(600000);
  matter_stop();
  matter_stop();
  advance(100000);
}

/* With a vendor side that has nothing to offer, NimBLE is asked for exactly what Matter asks
 * for without the coordinator, in the same order, and Matter sees the same events. */
static void nothing_to_offer_changes_nothing(void) {
  static op_t plain[64];
  static uint8_t plain_events[64];
  size_t plain_count, plain_event_count;

  reset();
  controller.synced = true; /* not engaged: the functions are NimBLE's own */
  matter.rx_handle = 4;
  matter.tx_handle = 6;
  registered[registered_count++] = matter_services;
  matter_scenario();
  plain_count = op_count;
  plain_event_count = matter.event_count;
  assert(plain_count == 11 && plain_event_count == 4);
  memcpy(plain, ops, plain_count * sizeof(op_t));
  memcpy(plain_events, matter.events, plain_event_count);
  unsigned plain_accesses = matter.accesses;

  start(BLE_VENDOR_NOTHING);
  matter_scenario();
  assert(op_count == plain_count && matter.event_count == plain_event_count);
  assert(memcmp(ops, plain, plain_count * sizeof(op_t)) == 0);
  assert(memcmp(matter.events, plain_events, plain_event_count) == 0);
  assert(matter.accesses == plain_accesses && state.router.refused == 0);
  assert(count_ops('T') == 0 && !controller.advertising);
}

/* Both advertisements under every transition of Matter's commissioning window. */
static void window_transitions(void) {
  share_t share;
  ble_coordinator_status_t status;

  /* A unit whose Matter window is closed: the vendor's advertisement alone, once the host is
   * up, at its unprovisioned interval. */
  start(BLE_VENDOR_UNPROVISIONED);
  assert(air() == BLE_ADV_NOBODY);
  advance(RETRY_MS);
  assert(air() == BLE_ADV_VENDOR &&
         controller.params.itvl_min == BLE_ADV_VENDOR_UNPROVISIONED_ITVL);
  assert(controller.data[8] == 0x58 && controller.data[11] == 0);
  share = watch(60000);
  assert(share.ms[BLE_ADV_VENDOR] == 60000 && count_ops('S') == 1);
  ble_coordinator_status(&status);
  assert(status.on_air == BLE_ADV_VENDOR && status.vendor_offer == BLE_VENDOR_UNPROVISIONED);

  /* The window opens: Matter's advertisement is on air when Matter's call returns, and it is
   * the only one for the whole fast phase. */
  assert(matter_advertise(true) == 0);
  assert(air() == BLE_ADV_MATTER && __wrap_ble_gap_adv_active() == 1);
  share = watch(30000);
  assert(share.ms[BLE_ADV_MATTER] == 30000 && share.longest_without_matter == 0);

  /* Slow phase: the two alternate, Matter first, 2000 ms to 700 ms. */
  size_t starts = count_ops('S');
  assert(matter_advertise(false) == 0);
  assert(air() == BLE_ADV_MATTER);
  share = watch(270000);
  assert(share.ms[BLE_ADV_MATTER] == 200000 && share.ms[BLE_ADV_VENDOR] == 70000);
  assert(share.ms[BLE_ADV_NOBODY] == 0 && share.longest_without_matter == 700);
  assert(count_ops('S') - starts == 201);
  assert(controller.params.itvl_min == 800 ||
         controller.params.itvl_min == BLE_ADV_VENDOR_SLICE_ITVL);

  /* Matter refreshes its advertisement in the middle of the vendor's slice (a change of
   * connectivity does that): Matter is on air at once and a new cycle begins. */
  advance(2300);
  assert(air() == BLE_ADV_VENDOR && controller.params.itvl_min == BLE_ADV_VENDOR_SLICE_ITVL);
  assert(matter_advertise(false) == 0);
  assert(air() == BLE_ADV_MATTER);
  share = watch(2000);
  assert(share.ms[BLE_ADV_MATTER] == 2000);
  assert(air() == BLE_ADV_VENDOR);

  /* The window is opened again while the vendor is on air, by whatever path: fast, alone. */
  assert(matter_advertise(true) == 0);
  share = watch(30000);
  assert(share.ms[BLE_ADV_MATTER] == 30000);

  /* The window closes: Matter's advertisement stops with Matter's call, the vendor's follows. */
  matter_stop();
  assert(air() == BLE_ADV_NOBODY && __wrap_ble_gap_adv_active() == 0);
  advance(SETTLE_MS);
  assert(air() == BLE_ADV_VENDOR &&
         controller.params.itvl_min == BLE_ADV_VENDOR_UNPROVISIONED_ITVL);
  matter_stop(); /* an idle advertiser: nothing happens, nothing is reported */
  share = watch(5000);
  assert(share.ms[BLE_ADV_VENDOR] == 5000);

  /* It closes while the vendor's slice is on air: Matter was not on air, nothing stops, and
   * the vendor goes on alone at its own interval. */
  assert(matter_advertise(false) == 0);
  advance(2300);
  assert(air() == BLE_ADV_VENDOR);
  size_t stops = count_ops('P');
  matter_stop();
  assert(count_ops('P') == stops && __wrap_ble_gap_adv_active() == 0);
  advance(SETTLE_MS);
  assert(air() == BLE_ADV_VENDOR &&
         controller.params.itvl_min == BLE_ADV_VENDOR_UNPROVISIONED_ITVL);
  /* The frame counter moves with every advertisement the vendor starts. */
  assert(controller.data[11] != 0);

  /* The vendor side has nothing more to offer: its advertisement ends. */
  ble_coordinator_set_vendor_offer(BLE_VENDOR_NOTHING);
  advance(SETTLE_MS);
  assert(air() == BLE_ADV_NOBODY);
  share = watch(10000);
  assert(share.ms[BLE_ADV_NOBODY] == 10000);

  /* A provisioned vendor side: alone at its long interval, the registered bit clear as on the
   * stock unit, and not at all while Matter advertises. */
  ble_coordinator_set_vendor_offer(BLE_VENDOR_PROVISIONED);
  advance(SETTLE_MS);
  assert(air() == BLE_ADV_VENDOR && controller.params.itvl_min == BLE_ADV_VENDOR_PROVISIONED_ITVL);
  assert(controller.data[8] == 0x58);
  assert(matter_advertise(false) == 0);
  share = watch(20000);
  assert(share.ms[BLE_ADV_MATTER] == 20000);
  matter_stop();
  advance(SETTLE_MS);
  assert(air() == BLE_ADV_VENDOR);
  assert(matter.event_count == 0 && count_ops('T') == 0 && state.router.refused == 0);
}

static void connections(void) {
  share_t share;
  ble_coordinator_status_t status;

  /* A commissioner connects in Matter's slice: the vendor's advertisement is not sent for as
   * long as the connection lives, and Matter has the event. */
  start(BLE_VENDOR_UNPROVISIONED);
  assert(matter_advertise(false) == 0);
  advance(500);
  uint16_t commissioner = phone_connects();
  assert(matter.event_count == 1 && matter.events[0] == BLE_GAP_EVENT_CONNECT);
  assert(matter.event_conn[0] == commissioner && __wrap_ble_gap_adv_active() == 0);
  matter_stop();
  share = watch(60000);
  assert(share.ms[BLE_ADV_NOBODY] == 60000);
  ble_coordinator_status(&status);
  assert(status.matter_connections == 1 && status.vendor_connections == 0);
  /* A build of the SDK that advertises beside its connection gets that advertisement, alone. */
  assert(matter_advertise(false) == 0);
  assert(controller.params.conn_mode == BLE_GAP_CONN_MODE_NON);
  share = watch(10000);
  assert(share.ms[BLE_ADV_MATTER] == 10000);
  matter_stop();
  /* The commissioner leaves: Matter has the event, and the vendor waits to see whether
   * Matter advertises again before it takes the air. */
  assert(phone_disconnects(commissioner) == 7);
  assert(matter.events[matter.event_count - 1] == BLE_GAP_EVENT_DISCONNECT);
  assert(air() == BLE_ADV_NOBODY);
  assert(matter_advertise(true) == 0);
  share = watch(30000);
  assert(share.ms[BLE_ADV_MATTER] == 30000);
  assert(matter_advertise(false) == 0);

  /* The vendor's application connects in the vendor's slice. Matter is told nothing; its
   * advertisement is back at once and is no longer interrupted. */
  advance(2100);
  assert(air() == BLE_ADV_VENDOR);
  size_t events = matter.event_count;
  uint16_t vendor = phone_connects();
  assert(matter.event_count == events && air() == BLE_ADV_MATTER);
  assert(__wrap_ble_gap_adv_active() == 1);
  ble_coordinator_status(&status);
  assert(status.vendor_connections == 1 && status.matter_connections == 0);
  assert(!status.vendor_authorised);
  uint32_t generation = status.vendor_generation;
  share = watch(BLE_ADV_VENDOR_UNAUTHORISED_MS - 1);
  assert(share.ms[BLE_ADV_MATTER] == BLE_ADV_VENDOR_UNAUTHORISED_MS - 1 && count_ops('T') == 0);
  /* Nothing authorised it in time: the connection is closed. */
  advance(1);
  assert(count_ops('T') == 1 && ops[op_count - 1].conn == vendor);
  assert(phone_disconnects(vendor) == 0);
  assert(matter.event_count == events);
  ble_coordinator_status(&status);
  assert(status.vendor_connections == 0 && status.vendor_generation != generation);
  /* The alternation is back. */
  share = watch(27000);
  assert(share.ms[BLE_ADV_VENDOR] >= 6300 && share.longest_without_matter <= 700);

  /* A vendor session is live when a commissioner connects: it is revoked at once and its
   * connection closed, even if it was authorised. */
  wait_for(BLE_ADV_VENDOR);
  vendor = phone_connects();
  state.router.authorised = true; /* as a verified completion would have left it */
  assert(air() == BLE_ADV_MATTER);
  advance(60000); /* an authorised session is not timed */
  assert(count_ops('T') == 1);
  commissioner = phone_connects();
  assert(count_ops('T') == 2 && ops[op_count - 1].conn == vendor);
  ble_coordinator_status(&status);
  assert(!status.vendor_authorised && status.vendor_connections == 1);
  assert(status.matter_connections == 1 && !state.router.session_open);
  /* Until its link is down, the vendor's connection reaches nothing. */
  assert(phone_writes(vendor, vendor_handles[XIAOMI_BLE_CH_TOKEN], (const uint8_t *)"\x01", 1) ==
         BLE_ATT_ERR_INSUFFICIENT_AUTHEN);
  assert(phone_writes(vendor, matter.rx_handle, (const uint8_t *)"\x01", 1) ==
         BLE_ATT_ERR_WRITE_NOT_PERMITTED);
  assert(phone_writes(commissioner, matter.rx_handle, (const uint8_t *)"\x01", 1) == 0);
  assert(matter.access_conn == commissioner);
  assert(phone_disconnects(vendor) == 0);
  share = watch(30000);
  assert(share.ms[BLE_ADV_NOBODY] == 30000); /* the commissioner is still connected */
  assert(phone_disconnects(commissioner) == 7);
  advance(SETTLE_MS);
  assert(air() == BLE_ADV_VENDOR); /* Matter did not ask again: the vendor alone */

  /* A connection is being made from Matter's advertisement when the vendor's slice is due:
   * the controller refuses to stop, nothing of the vendor's is started, and the connection
   * is Matter's. */
  start(BLE_VENDOR_UNPROVISIONED);
  assert(matter_advertise(false) == 0);
  advance(1999);
  controller.stop_fails = 1;
  advance(1);
  assert(air() == BLE_ADV_MATTER && count_ops('S') == 1);
  commissioner = phone_connects();
  assert(matter.connections == 1 && state.router.slots[0].owner == BLE_OWNER_MATTER);
  share = watch(5000);
  assert(share.ms[BLE_ADV_NOBODY] == 5000);
  assert(phone_disconnects(commissioner) == 7);
  /* The same with no connection after all: the next try succeeds. */
  assert(matter_advertise(false) == 0);
  advance(1999);
  controller.stop_fails = 1;
  advance(1);
  assert(air() == BLE_ADV_MATTER);
  advance(RETRY_MS);
  assert(air() == BLE_ADV_VENDOR || air() == BLE_ADV_MATTER);
  share = watch(27000);
  assert(share.ms[BLE_ADV_VENDOR] >= 6300 && share.longest_without_matter <= 700);

  /* A connection is being made from the vendor's advertisement when Matter asks: Matter's
   * call succeeds, as it would alone, and its advertisement starts when the event is in. */
  advance(2700 - (port.now - state.matter_since_ms) % 2700 + 2100);
  assert(air() == BLE_ADV_VENDOR);
  controller.stop_fails = 1;
  assert(matter_advertise(true) == 0 && __wrap_ble_gap_adv_active() == 1);
  assert(air() == BLE_ADV_VENDOR);
  vendor = phone_connects();
  assert(air() == BLE_ADV_MATTER && controller.params.itvl_min == 40);
  assert(phone_disconnects(vendor) == 0);

  /* A second vendor connection cannot be made: there is no vendor advertisement to answer
   * while one exists. Should the host report one all the same, it is closed. */
  start(BLE_VENDOR_UNPROVISIONED);
  advance(RETRY_MS);
  vendor = phone_connects();
  assert(air() == BLE_ADV_NOBODY);
  struct ble_gap_event second = {.type = BLE_GAP_EVENT_CONNECT};
  second.connect.conn_handle = 5;
  assert(gap_event(&second, (void *)(uintptr_t)BLE_OWNER_VENDOR) == 0);
  assert(count_ops('T') == 1 && ops[op_count - 1].conn == 5 && state.router.vendor_conn == vendor);
  /* A connection attempt that failed: the advertisement is simply started again. */
  assert(phone_disconnects(vendor) == 0);
  advance(SETTLE_MS);
  assert(air() == BLE_ADV_VENDOR);
  controller.advertising = controller.host_active = false;
  second.connect.status = BLE_HS_ERR_HCI_BASE + 0x3e;
  assert(gap_event(&second, (void *)(uintptr_t)BLE_OWNER_VENDOR) == 0);
  assert(air() == BLE_ADV_VENDOR && state.router.vendor_conn == BLE_ROUTER_NO_CONNECTION);
  /* An advertisement the controller ended by itself. */
  struct ble_gap_event complete = {.type = BLE_GAP_EVENT_ADV_COMPLETE};
  controller.advertising = controller.host_active = false;
  assert(gap_event(&complete, (void *)(uintptr_t)BLE_OWNER_VENDOR) == 0);
  advance(SETTLE_MS);
  assert(air() == BLE_ADV_VENDOR);
  assert(matter_advertise(true) == 0);
  controller.advertising = controller.host_active = false;
  assert(gap_event(&complete, (void *)(uintptr_t)BLE_OWNER_MATTER) == 7);
  assert(__wrap_ble_gap_adv_active() == 0);
}

/* The controller accepts a connection in the moment the advertisement is changed from one
 * stack's to the other's. NimBLE reports it as made from the new advertisement; it may have been
 * made from the old one. Nobody is told until the connection touches an attribute. */
static void ambiguous_connections(void) {
  share_t share;
  ble_coordinator_status_t status;
  struct ble_gap_event mtu = {.type = BLE_GAP_EVENT_MTU};
  uint16_t phone;

  /* A commissioner is accepted at the end of Matter's slice and reported in the vendor's. */
  start(BLE_VENDOR_UNPROVISIONED);
  assert(matter_advertise(false) == 0);
  advance(1999);
  phone_is_accepted();
  advance(1);
  assert(controller.advertising && controller.cb_arg == (void *)(uintptr_t)BLE_OWNER_VENDOR);
  phone = phone_is_reported();
  mtu.mtu.conn_handle = phone;
  /* Not the vendor's session, not yet Matter's connection: Matter has heard nothing, the
   * vendor's advertisement is off the air, Matter's is back. */
  assert(matter.event_count == 0 && state.router.vendor_conn == BLE_ROUTER_NO_CONNECTION);
  assert(ble_router_owner(&state.router, phone) == BLE_OWNER_CONTESTED);
  assert(air() == BLE_ADV_MATTER && __wrap_ble_gap_adv_active() == 1);
  share = watch(3000);
  assert(share.ms[BLE_ADV_MATTER] == 3000);
  assert(phone_event(phone, &mtu) == 0 && matter.event_count == 0);
  /* Its first write is to Matter's characteristic: Matter is told of the connection first,
   * then gets the write, and everything after it. */
  assert(phone_writes(phone, matter.rx_handle, (const uint8_t *)"\x65", 1) == 0);
  assert(matter.event_count == 1 && matter.events[0] == BLE_GAP_EVENT_CONNECT);
  assert(matter.event_conn[0] == phone && matter.accesses == 1 && matter.access_conn == phone);
  assert(ble_router_owner(&state.router, phone) == BLE_OWNER_MATTER);
  matter_stop(); /* as the SDK does with its one connection */
  assert(phone_subscribes(phone, matter.tx_handle, true) == 7);
  assert(phone_event(phone, &mtu) == 7);
  assert(phone_writes(phone, vendor_handles[XIAOMI_BLE_CH_TOKEN], (const uint8_t *)"\x01", 1) ==
         BLE_ATT_ERR_WRITE_NOT_PERMITTED);
  share = watch(BLE_ADV_VENDOR_UNAUTHORISED_MS * 2);
  assert(share.ms[BLE_ADV_NOBODY] == BLE_ADV_VENDOR_UNAUTHORISED_MS * 2 && count_ops('T') == 0);
  assert(phone_disconnects(phone) == 7 && matter.event_count == 4 && matter.connections == 0);

  /* The same, and its first use is the subscription to Matter's characteristic. */
  start(BLE_VENDOR_UNPROVISIONED);
  assert(matter_advertise(false) == 0);
  advance(1999);
  phone_is_accepted();
  advance(1);
  phone = phone_is_reported();
  assert(phone_subscribes(phone, 99, true) == 0 && matter.event_count == 0);
  assert(phone_subscribes(phone, matter.tx_handle, true) == 7);
  assert(matter.event_count == 2 && matter.events[0] == BLE_GAP_EVENT_CONNECT);
  assert(matter.events[1] == BLE_GAP_EVENT_SUBSCRIBE && matter.event_conn[1] == phone);
  assert(phone_disconnects(phone) == 7);

  /* The vendor's application is accepted at the end of the vendor's slice and reported in
   * Matter's. Matter is not told, and is never told. */
  start(BLE_VENDOR_UNPROVISIONED);
  assert(matter_advertise(false) == 0);
  advance(2699);
  assert(air() == BLE_ADV_VENDOR);
  phone_is_accepted();
  advance(1);
  assert(controller.advertising && controller.cb_arg == (void *)(uintptr_t)BLE_OWNER_MATTER);
  phone = phone_is_reported();
  assert(matter.event_count == 0 && air() == BLE_ADV_MATTER && __wrap_ble_gap_adv_active() == 1);
  ble_coordinator_status(&status);
  assert(status.matter_connections == 0 && status.vendor_connections == 0);
  /* Its first use is a subscription to the vendor's characteristic: the vendor's session. */
  advance(400);
  assert(phone_subscribes(phone, vendor_handles[XIAOMI_BLE_CH_CONTROL], true) == 0);
  assert(state.router.vendor_conn == phone && state.router.session_open);
  assert(state.router.subscribed == (1u << XIAOMI_BLE_CH_CONTROL));
  assert(phone_writes(phone, vendor_handles[XIAOMI_BLE_CH_TOKEN], (const uint8_t *)"\x01", 1) ==
         BLE_ATT_ERR_INSUFFICIENT_AUTHEN);
  assert(phone_writes(phone, matter.rx_handle, (const uint8_t *)"\x65", 1) ==
         BLE_ATT_ERR_WRITE_NOT_PERMITTED);
  /* The session's time runs from its first use; Matter's advertisement is not interrupted. */
  share = watch(BLE_ADV_VENDOR_UNAUTHORISED_MS - 1);
  assert(share.ms[BLE_ADV_MATTER] == BLE_ADV_VENDOR_UNAUTHORISED_MS - 1 && count_ops('T') == 0);
  advance(1);
  assert(count_ops('T') == 1 && ops[op_count - 1].conn == phone);
  assert(phone_disconnects(phone) == 0 && matter.event_count == 0 && matter.accesses == 0);

  /* The same, and its first use is a write to the vendor's characteristic. */
  start(BLE_VENDOR_UNPROVISIONED);
  assert(matter_advertise(false) == 0);
  advance(2699);
  phone_is_accepted();
  advance(1);
  phone = phone_is_reported();
  assert(phone_writes(phone, vendor_handles[XIAOMI_BLE_CH_TOKEN], (const uint8_t *)"\x01", 1) ==
         BLE_ATT_ERR_INSUFFICIENT_AUTHEN);
  assert(state.router.vendor_conn == phone && matter.event_count == 0);
  assert(phone_disconnects(phone) == 0);

  /* A connection that never shows whose it is: closed when its time is up; while it lives
   * the vendor's advertisement is not sent, and Matter never hears of it. */
  start(BLE_VENDOR_UNPROVISIONED);
  assert(matter_advertise(false) == 0);
  advance(1999);
  phone_is_accepted();
  advance(1);
  phone = phone_is_reported();
  share = watch(BLE_ADV_VENDOR_UNAUTHORISED_MS - 1);
  assert(share.ms[BLE_ADV_MATTER] == BLE_ADV_VENDOR_UNAUTHORISED_MS - 1 && count_ops('T') == 0);
  advance(1);
  assert(count_ops('T') == 1 && ops[op_count - 1].conn == phone);
  assert(phone_disconnects(phone) == 0 && matter.event_count == 0);
  share = watch(27000);
  assert(share.ms[BLE_ADV_VENDOR] >= 6300 && share.longest_without_matter <= 700);

  /* Matter opens its window while the vendor's advertisement, alone on air, has just been
   * answered: the connection is reported as Matter's and is of unknown owner. */
  start(BLE_VENDOR_UNPROVISIONED);
  advance(RETRY_MS);
  assert(air() == BLE_ADV_VENDOR);
  phone_is_accepted();
  assert(matter_advertise(true) == 0);
  phone = phone_is_reported();
  assert(matter.event_count == 0 && air() == BLE_ADV_MATTER);
  assert(controller.params.itvl_min == 40 && __wrap_ble_gap_adv_active() == 1);
  assert(phone_reads(phone, vendor_handles[XIAOMI_BLE_CH_VERSION]) == 0 && read_back.length == 0);
  assert(state.router.vendor_conn == phone && matter.event_count == 0);
  /* A commissioner then connects to Matter's advertisement: beyond doubt Matter's, and the
   * vendor's session gives way. */
  advance(AMBIGUOUS_MS);
  uint16_t commissioner = phone_connects();
  assert(matter.event_count == 1 && matter.event_conn[0] == commissioner);
  assert(count_ops('T') == 1 && ops[op_count - 1].conn == phone);

  /* Matter restarting its own advertisement is no change of owner: nothing is ambiguous. */
  start(BLE_VENDOR_NOTHING);
  assert(matter_advertise(true) == 0);
  advance(30000);
  phone_is_accepted();
  assert(matter_advertise(false) == 0);
  phone = phone_is_reported();
  assert(matter.event_count == 1 && ble_router_owner(&state.router, phone) == BLE_OWNER_MATTER);
}

/* A long random walk: Matter opens, refreshes and closes its window, phones answer whatever
 * is on air (some in the moment the advertisement changes), use it, try the other stack's
 * service and leave, and the vendor's offer changes. What must hold at every step is checked
 * against what the fixture knows and the coordinator cannot: which advertisement each phone
 * really answered. */
#define WALKERS 3
static struct {
  uint16_t handle; /* 0: not connected */
  ble_adv_owner_t answered;
  bool reported, used;
} walkers[WALKERS];
static uint32_t walk_seed;
static bool walk_window_open, walk_fast, walk_off_air;

static uint32_t walk_random(uint32_t below) {
  walk_seed ^= walk_seed << 13;
  walk_seed ^= walk_seed >> 17;
  walk_seed ^= walk_seed << 5;
  return walk_seed % below;
}

static bool matter_was_told_of(uint16_t handle) { return matter.knows[handle & 15]; }

/* The SDK's reaction to what it has been told: with a connection it stops advertising, and
 * when its connection is gone and its window is open it advertises again. */
static void walk_matter_reacts(unsigned connections_before) {
  if (matter.connections > connections_before)
    matter_stop();
  if (matter.connections < connections_before && matter.connections == 0 && walk_window_open)
    assert(matter_advertise(walk_fast) == 0);
}

/* Connections the coordinator closed are closed. */
static void walk_deliver_terminations(size_t ops_before) {
  for (size_t i = ops_before; i < op_count; i++)
    if (ops[i].op == 'T')
      for (int w = 0; w < WALKERS; w++)
        if (walkers[w].handle == ops[i].conn && links[ops[i].conn].up) {
          unsigned before = matter.connections;
          (void)phone_disconnects(walkers[w].handle);
          walkers[w].handle = 0;
          walk_matter_reacts(before);
        }
}

/* A connection the controller accepted is reported to the host at once: after the
 * coordinator's next move if it makes one in the same moment, within a millisecond otherwise.
 * NimBLE drops it if it no longer believes an advertisement is in force. Returns how many of
 * them the coordinator took as being of unknown owner. */
static unsigned walk_report_pending(void) {
  unsigned contested = 0;
  for (int w = 0; w < WALKERS; w++)
    if (walkers[w].handle != 0 && !walkers[w].reported) {
      if (controller.host_active) {
        unsigned unknown = ble_router_count(&state.router, BLE_OWNER_CONTESTED);
        unsigned told = matter.connections;
        walkers[w].handle = phone_is_reported();
        walkers[w].reported = true;
        contested += ble_router_count(&state.router, BLE_OWNER_CONTESTED) - unknown;
        walk_matter_reacts(told);
      } else {
        walkers[w].handle = 0;
      }
    }
  return contested;
}

static void walk_check(uint32_t *without_matter) {
  ble_adv_owner_t owner = air();
  bool pending = false;
  for (int w = 0; w < WALKERS; w++) {
    if (walkers[w].handle == 0)
      continue;
    pending = pending || !walkers[w].reported;
    if (!walkers[w].reported)
      continue;
    /* The vendor's application is never announced to Matter unless it first touched
     * Matter's service, which these phones do not. */
    if (walkers[w].answered == BLE_ADV_VENDOR)
      assert(!matter_was_told_of(walkers[w].handle));
    /* A commissioner is never in the vendor's session. */
    if (walkers[w].answered == BLE_ADV_MATTER)
      assert(state.router.vendor_conn != walkers[w].handle);
  }
  /* While Matter has a connection, the vendor's advertisement is not on air. */
  if (matter.connections != 0)
    assert(owner != BLE_ADV_VENDOR);
  /* A vendor side with nothing to offer is never advertised, and never without a product. */
  if (effective_offer() == BLE_VENDOR_NOTHING)
    assert(owner != BLE_ADV_VENDOR);
  /* In Matter's fast phase nothing else is on air; in its slow phase it is never off the air
   * for longer than the vendor's slice. A connection the controller has accepted and not yet
   * reported keeps the air silent for both, as it does without the coordinator. */
  if (state.matter_active && !pending) {
    if (walk_fast)
      assert(owner == BLE_ADV_MATTER);
    if (owner == BLE_ADV_MATTER || !walk_off_air)
      *without_matter = port.now; /* since when Matter's advertisement is off the air */
    walk_off_air = owner != BLE_ADV_MATTER;
    assert(port.now - *without_matter <= BLE_ADV_VENDOR_SLICE_MAX_MS);
  } else {
    walk_off_air = false;
  }
}

static void random_walk(uint32_t seed, unsigned steps) {
  uint32_t without_matter = 0;
  unsigned connected[3] = {0, 0, 0}, contested = 0;

  start(BLE_VENDOR_UNPROVISIONED);
  memset(walkers, 0, sizeof(walkers));
  walk_seed = seed;
  walk_window_open = walk_fast = walk_off_air = false;
  for (unsigned step = 0; step < steps; step++) {
    size_t ops_before = op_count;
    unsigned told_before = matter.connections;
    int w = (int)walk_random(WALKERS);
    matter.event_count = matter.event_count > 200 ? 0 : matter.event_count;
    switch (walk_random(12)) {
    case 0:
    case 1:
    case 2:
      for (uint32_t ms = walk_random(900) + 1; ms != 0; ms--) {
        advance(1);
        contested += walk_report_pending();
        walk_deliver_terminations(ops_before);
        ops_before = op_count;
        walk_check(&without_matter);
      }
      break;
    case 3: /* Matter opens or refreshes its window */
    case 4:
      if (matter.connections == 0) {
        walk_window_open = true;
        walk_fast = walk_random(2) != 0;
        assert(matter_advertise(walk_fast) == 0);
      }
      break;
    case 5: /* Matter closes it */
      walk_window_open = false;
      matter_stop();
      break;
    case 6: /* the controller accepts a phone; the host hears of it now or later */
    case 7:
      if (walkers[w].handle == 0 && controller.advertising &&
          controller.params.conn_mode == BLE_GAP_CONN_MODE_UND) {
        bool any_pending = false;
        for (int other = 0; other < WALKERS; other++)
          any_pending = any_pending || (walkers[other].handle != 0 && !walkers[other].reported);
        if (any_pending)
          break;
        walkers[w].answered = air();
        walkers[w].used = false;
        connected[walkers[w].answered]++;
        if (walk_random(3) != 0) {
          walkers[w].handle = phone_connects();
          walkers[w].reported = true;
        } else {
          phone_is_accepted();
          walkers[w].handle = BLE_HS_CONN_HANDLE_NONE; /* no handle yet */
          walkers[w].reported = false;
        }
      }
      break;
    case 8: /* its first use: the service of the advertisement it answered */
      if (walkers[w].handle != 0 && walkers[w].reported && !walkers[w].used) {
        walkers[w].used = true;
        if (walkers[w].answered == BLE_ADV_MATTER) {
          /* A commissioner is always served, and Matter knows the connection by then. */
          assert(phone_writes(walkers[w].handle, matter.rx_handle, (const uint8_t *)"\x65", 1) ==
                 0);
          assert(matter.access_conn == walkers[w].handle);
          assert(matter_was_told_of(walkers[w].handle));
        } else if (walk_random(2) != 0) {
          (void)phone_subscribes(walkers[w].handle, vendor_handles[XIAOMI_BLE_CH_CONTROL], true);
        } else {
          int rc = phone_writes(walkers[w].handle, vendor_handles[XIAOMI_BLE_CH_TOKEN],
                                (const uint8_t *)"\x01", 1);
          /* Refused by the provider, or because a vendor session already exists. */
          assert(rc == BLE_ATT_ERR_INSUFFICIENT_AUTHEN || rc == BLE_ATT_ERR_WRITE_NOT_PERMITTED);
        }
      }
      break;
    case 9: /* then it tries the other stack's service: never served */
      if (walkers[w].handle != 0 && walkers[w].reported && walkers[w].used) {
        unsigned accesses = matter.accesses;
        if (walkers[w].answered == BLE_ADV_MATTER) {
          assert(phone_writes(walkers[w].handle, vendor_handles[XIAOMI_BLE_CH_TOKEN],
                              (const uint8_t *)"\x01", 1) == BLE_ATT_ERR_WRITE_NOT_PERMITTED);
        } else if (state.router.vendor_conn == walkers[w].handle) {
          assert(phone_writes(walkers[w].handle, matter.rx_handle, (const uint8_t *)"\x65", 1) ==
                 BLE_ATT_ERR_WRITE_NOT_PERMITTED);
          assert(matter.accesses == accesses);
        }
      }
      break;
    case 10: /* it leaves */
      if (walkers[w].handle != 0 && walkers[w].reported) {
        (void)phone_disconnects(walkers[w].handle);
        walkers[w].handle = 0;
      }
      break;
    default: /* the vendor's offer changes, and is acted on a moment later */
      ble_coordinator_set_vendor_offer((ble_vendor_offer_t)walk_random(3));
      advance(SETTLE_MS);
      break;
    }
    contested += walk_report_pending();
    walk_matter_reacts(told_before);
    walk_deliver_terminations(ops_before);
    walk_check(&without_matter);
  }
  /* The walk went through what it is meant to test. */
  assert(connected[BLE_ADV_MATTER] > steps / 400 && connected[BLE_ADV_VENDOR] > steps / 400);
  assert(contested > 0);
}

/* The synthetic provider of this fixture authorises on the byte 0xa5. */
static unsigned provider_writes, provider_closed;
static xiaomi_ble_auth_result_t provider_write(void *context, uint16_t conn, uint32_t generation,
                                               uint8_t channel, const uint8_t *data,
                                               size_t length) {
  xiaomi_ble_auth_result_t result = {XIAOMI_BLE_AUTH_REFUSED, conn, generation};
  (void)context;
  (void)channel;
  provider_writes++;
  if (length == 1 && data[0] == 0xa5)
    result.verdict = XIAOMI_BLE_AUTH_REGISTERED;
  return result;
}
static void provider_closed_cb(void *context, uint32_t generation) {
  (void)context;
  (void)generation;
  provider_closed++;
}
static const xiaomi_ble_auth_provider_t synthetic_provider = {provider_write, provider_closed_cb,
                                                              NULL};

static void routing(void) {
  static const uint8_t long_value[XIAOMI_BLE_WRITE_MAX + 1] = {0};
  ble_coordinator_status_t status;
  uint16_t control, auth, version;

  start(BLE_VENDOR_UNPROVISIONED);
  control = vendor_handles[XIAOMI_BLE_CH_CONTROL];
  auth = vendor_handles[XIAOMI_BLE_CH_TOKEN];
  version = vendor_handles[XIAOMI_BLE_CH_VERSION];

  /* A Matter connection: Matter's characteristics and events are Matter's, with what Matter's
   * callbacks return; the vendor's characteristics are closed to it. */
  assert(matter_advertise(true) == 0);
  uint16_t commissioner = phone_connects();
  assert(phone_writes(commissioner, matter.rx_handle, (const uint8_t *)"\x65", 1) == 0);
  assert(phone_reads(commissioner, matter.tx_handle) == 0);
  assert(matter.accesses == 2 && matter.access_conn == commissioner);
  assert(phone_subscribes(commissioner, matter.tx_handle, true) == 7);
  assert(phone_subscribes(commissioner, control, true) == 7);
  assert(matter.event_count == 3 && state.router.subscribed == 0);
  assert(phone_writes(commissioner, auth, (const uint8_t *)"\xa5", 1) ==
         BLE_ATT_ERR_WRITE_NOT_PERMITTED);
  assert(phone_writes(commissioner, control, (const uint8_t *)"\xa5", 1) ==
         BLE_ATT_ERR_WRITE_NOT_PERMITTED);
  assert(phone_reads(commissioner, version) == BLE_ATT_ERR_READ_NOT_PERMITTED);
  ble_coordinator_status(&status);
  assert(status.refused == 3 && !status.vendor_authorised);
  /* A read NimBLE makes for itself, with no connection, is Matter's too. */
  assert(phone_reads(BLE_HS_CONN_HANDLE_NONE, matter.tx_handle) == 0 && matter.accesses == 3);
  assert(phone_disconnects(commissioner) == 7);
  advance(SETTLE_MS);

  /* A vendor connection: Matter's characteristics are closed to it and Matter's callbacks
   * are not run, not even for a subscription to Matter's own characteristic. */
  assert(air() == BLE_ADV_VENDOR);
  size_t events = matter.event_count;
  uint16_t vendor = phone_connects();
  state.router.provider = &synthetic_provider;
  provider_writes = provider_closed = 0;
  assert(phone_writes(vendor, matter.rx_handle, (const uint8_t *)"\x65", 1) ==
         BLE_ATT_ERR_WRITE_NOT_PERMITTED);
  assert(phone_reads(vendor, matter.tx_handle) == BLE_ATT_ERR_READ_NOT_PERMITTED);
  assert(phone_subscribes(vendor, matter.tx_handle, true) == 0);
  struct ble_gap_event mtu = {.type = BLE_GAP_EVENT_MTU};
  assert(phone_event(vendor, &mtu) == 0);
  assert(matter.accesses == 3 && matter.event_count == events && state.router.subscribed == 0);
  /* Its own characteristics: subscriptions are kept per channel, only the product and version
   * characteristics are read (empty before a registration), and writes are bounded before
   * anything looks at them. */
  assert(phone_subscribes(vendor, control, true) == 0 && phone_subscribes(vendor, auth, true) == 0);
  assert(state.router.subscribed == ((1u << XIAOMI_BLE_CH_CONTROL) | (1u << XIAOMI_BLE_CH_TOKEN)));
  assert(phone_subscribes(vendor, auth, false) == 0);
  assert(state.router.subscribed == (1u << XIAOMI_BLE_CH_CONTROL));
  assert(phone_reads(vendor, version) == 0 && read_back.length == 0);
  assert(phone_reads(vendor, control) == BLE_ATT_ERR_READ_NOT_PERMITTED);
  assert(phone_reads(vendor, auth) == BLE_ATT_ERR_READ_NOT_PERMITTED);
  assert(phone_writes(vendor, version, (const uint8_t *)"\xa5", 1) ==
         BLE_ATT_ERR_WRITE_NOT_PERMITTED);
  assert(phone_writes(vendor, auth, long_value, sizeof(long_value)) ==
         BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN);
  assert(phone_writes(vendor, auth, long_value, 0) == BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN);
  assert(provider_writes == 0);
  assert(phone_writes(vendor, auth, long_value, XIAOMI_BLE_WRITE_MAX) ==
         BLE_ATT_ERR_INSUFFICIENT_AUTHEN);
  assert(provider_writes == 1 && !state.router.authorised);
  /* The synthetic completion authorises this connection, and the disconnection ends it. */
  assert(phone_writes(vendor, auth, (const uint8_t *)"\xa5", 1) == 0);
  ble_coordinator_status(&status);
  assert(status.vendor_authorised && provider_writes == 2);
  uint32_t generation = status.vendor_generation;
  advance(BLE_ADV_VENDOR_UNAUTHORISED_MS * 4);
  assert(count_ops('T') == 0);
  assert(phone_disconnects(vendor) == 0);
  ble_coordinator_status(&status);
  assert(!status.vendor_authorised && status.vendor_generation != generation);
  assert(provider_closed == 1 && state.router.subscribed == 0);
  /* The next connection starts unauthorised and unsubscribed. */
  advance(SETTLE_MS);
  vendor = phone_connects();
  assert(!state.router.authorised && state.router.subscribed == 0);
  assert(!ble_router_can_notify(&state.router, vendor, generation, XIAOMI_BLE_CH_CONTROL));
  assert(phone_disconnects(vendor) == 0);

  /* The firmware's own provider, with nothing to go on: whatever one byte is written, nothing
   * authorises. */
  start(BLE_VENDOR_UNPROVISIONED);
  advance(RETRY_MS);
  vendor = phone_connects();
  assert(state.router.provider == &state.provider);
  for (unsigned value = 0; value < 256; value++) {
    uint8_t byte = (uint8_t)value;
    assert(phone_writes(vendor, vendor_handles[XIAOMI_BLE_CH_TOKEN], &byte, 1) ==
           BLE_ATT_ERR_INSUFFICIENT_AUTHEN);
    assert(phone_writes(vendor, vendor_handles[XIAOMI_BLE_CH_CONTROL], &byte, 1) ==
           BLE_ATT_ERR_INSUFFICIENT_AUTHEN);
  }
  ble_coordinator_status(&status);
  assert(!status.vendor_authorised && status.refused == 512 && notified.count == 0);
}

/* ---- The vendor's session, as the phone application drives it ---- */

static const uint8_t unit_address[6] = {0xa6, 0xa5, 0xa4, 0xa3, 0xa2, 0xa1};

static void put_le32(uint8_t *p, uint32_t v) {
  for (int i = 0; i < 4; i++)
    p[i] = (uint8_t)(v >> (8 * i));
}

static uint32_t get_le32(const uint8_t *p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* The answer to the latest write, on the token characteristic of this connection. */
static bool answered(uint16_t conn, unsigned *seen, size_t length) {
  if (notified.count == *seen)
    return false;
  *seen = notified.count;
  assert(notified.conn == conn && notified.handle == vendor_handles[XIAOMI_BLE_CH_TOKEN]);
  assert(notified.length == length);
  return true;
}

static void phone_registers(uint16_t conn, uint16_t product, const uint8_t token[12]) {
  uint8_t word[4], mix[8], cipher[12];
  unsigned seen = notified.count;
  put_le32(word, XIAOMI_BLE_REGISTER_START);
  assert(phone_writes(conn, vendor_handles[XIAOMI_BLE_CH_CONTROL], word, 4) == 0);
  xiaomi_ble_mix_a(unit_address, product, mix);
  xiaomi_ble_rc4(mix, 8, token, cipher, 12);
  assert(phone_writes(conn, vendor_handles[XIAOMI_BLE_CH_TOKEN], cipher, 12) == 0);
  assert(answered(conn, &seen, 12));
  put_le32(word, XIAOMI_BLE_REGISTER_CONFIRM);
  xiaomi_ble_rc4(token, 12, word, cipher, 4);
  assert(phone_writes(conn, vendor_handles[XIAOMI_BLE_CH_TOKEN], cipher, 4) == 0);
  assert(!answered(conn, &seen, 0));
}

static int phone_logs_in(uint16_t conn, const uint8_t token[12], bool right) {
  uint8_t word[4], nonce[4], key[12], cipher[4];
  unsigned seen = notified.count;
  put_le32(word, XIAOMI_BLE_LOGIN_START);
  assert(phone_writes(conn, vendor_handles[XIAOMI_BLE_CH_CONTROL], word, 4) == 0);
  assert(answered(conn, &seen, 4));
  xiaomi_ble_rc4(token, 12, notified.data, nonce, 4);
  memcpy(key, token, 12);
  for (int i = 0; i < 4; i++)
    key[i] ^= nonce[i];
  put_le32(word, right ? XIAOMI_BLE_LOGIN_CONFIRM : 1u);
  xiaomi_ble_rc4(key, 12, word, cipher, 4);
  int rc = phone_writes(conn, vendor_handles[XIAOMI_BLE_CH_TOKEN], cipher, 4);
  assert(answered(conn, &seen, 4));
  xiaomi_ble_rc4(key, 12, notified.data, word, 4);
  assert(get_le32(word) == XIAOMI_BLE_LOGIN_ANSWER);
  return rc;
}

/* One provisioning frame, [length, type, data], under the token, on the Wi-Fi characteristic. */
static void wifi_frame(uint16_t vendor, const uint8_t token[12], uint8_t length, uint8_t type,
                       const char *data, size_t size) {
  uint8_t plain[20], cipher[20];
  plain[0] = length;
  plain[1] = type;
  memcpy(plain + 2, data, size);
  xiaomi_ble_rc4(token, 12, plain, cipher, size + 2);
  assert(phone_writes(vendor, vendor_handles[XIAOMI_BLE_CH_WIFI], cipher, size + 2) == 0);
}

static void vendor_session(void) {
  static const uint8_t token[12] = {0xc1, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6,
                                    0xc7, 0xc8, 0xc9, 0xca, 0xcb, 0xcc};
  ble_coordinator_status_t status;
  uint8_t version[20];
  uint16_t vendor;

  /* The MCU gave its product and version numbers: the advertisement and the exchange use
   * them, and the capability that announces the Wi-Fi address carries its last two bytes. */
  reset();
  fixture_capability = 0x1d;
  unit.product = 1182;
  unit.version = 7;
  ble_coordinator_set_vendor_offer(BLE_VENDOR_UNPROVISIONED);
  matter_init();
  advance(RETRY_MS);
  assert(air() == BLE_ADV_VENDOR);
  vendor = phone_connects();
  /* Product and version read empty before a registration. */
  assert(phone_reads(vendor, vendor_handles[XIAOMI_BLE_CH_PRODUCT]) == 0 && read_back.length == 0);
  assert(phone_reads(vendor, vendor_handles[XIAOMI_BLE_CH_VERSION]) == 0 && read_back.length == 0);
  /* Not subscribed: the exchange goes on, nothing is notified. */
  uint8_t word[4];
  put_le32(word, XIAOMI_BLE_REGISTER_START);
  assert(phone_writes(vendor, vendor_handles[XIAOMI_BLE_CH_CONTROL], word, 4) == 0);
  assert(phone_writes(vendor, vendor_handles[XIAOMI_BLE_CH_TOKEN], token, 12) == 0);
  assert(notified.count == 0);
  assert(phone_disconnects(vendor) == 0);
  advance(SETTLE_MS);

  /* Subscribed: the registration completes; the version reads under the new token. */
  vendor = phone_connects();
  assert(phone_subscribes(vendor, vendor_handles[XIAOMI_BLE_CH_TOKEN], true) == 0);
  phone_registers(vendor, 1182, token);
  ble_coordinator_status(&status);
  assert(status.vendor_authorised);
  assert(phone_reads(vendor, vendor_handles[XIAOMI_BLE_CH_VERSION]) == 0 && read_back.length == 20);
  xiaomi_ble_rc4(token, 12, read_back.data, version, 20);
  assert(strcmp((const char *)version, "1.4.1_0007") == 0);
  /* The Wi-Fi set-up: frames under the token; the password's last one hands the candidate,
   * with the registration, to the broker, outside the lock. */
  wifi_frame(vendor, token, 8, XIAOMI_BLE_NET_START, "\x08\x07\x06\x05\x04\x03\x02\x01", 8);
  wifi_frame(vendor, token, 4, XIAOMI_BLE_NET_SSID, "home", 4);
  assert(unit.provisions == 0);
  wifi_frame(vendor, token, 9, XIAOMI_BLE_NET_PASSWORD, "secret-pw", 9);
  assert(unit.provisions == 1 && unit.candidate.account == 0x0102030405060708ull);
  assert(!strcmp(unit.candidate.ssid, "home") && !strcmp(unit.candidate.password, "secret-pw"));
  assert(!memcmp(unit.registration, token, 12));
  /* Its status once a second, on the Wi-Fi characteristic once subscribed; idle is not sent. */
  unsigned before = notified.count;
  unit.status = XIAOMI_BLE_NET_STATUS_STARTED;
  advance(1000);
  assert(notified.count == before && state.provisioning);
  assert(phone_subscribes(vendor, vendor_handles[XIAOMI_BLE_CH_WIFI], true) == 0);
  advance(1000);
  assert(notified.count == before + 1 && notified.handle == vendor_handles[XIAOMI_BLE_CH_WIFI]);
  assert(notified.length == 1 && notified.data[0] == XIAOMI_BLE_NET_STATUS_STARTED);
  unit.status = XIAOMI_BLE_NET_STATUS_ADDRESSED;
  advance(1000);
  assert(notified.count == before + 2 && notified.data[0] == XIAOMI_BLE_NET_STATUS_ADDRESSED);
  unit.status = XIAOMI_BLE_NET_STATUS_IDLE;
  advance(1000);
  assert(notified.count == before + 2);
  notified.mbuf_fails = true;
  unit.status = XIAOMI_BLE_NET_STATUS_STARTED;
  advance(1000);
  assert(notified.count == before + 2);
  notified.mbuf_fails = false;
  /* The phone cancels. */
  wifi_frame(vendor, token, 0, XIAOMI_BLE_NET_CANCEL, "", 0);
  assert(unit.cancels == 1);
  /* No buffer for the answers: the login goes on unanswered, and a proof the phone could not
   * make fails it. */
  before = notified.count;
  notified.mbuf_fails = true;
  put_le32(word, XIAOMI_BLE_LOGIN_START);
  assert(phone_writes(vendor, vendor_handles[XIAOMI_BLE_CH_CONTROL], word, 4) == 0);
  assert(phone_writes(vendor, vendor_handles[XIAOMI_BLE_CH_TOKEN], word, 4) == 0);
  assert(notified.count == before);
  notified.mbuf_fails = false;
  /* A wrong proof: the write is taken, the answer goes out, nothing is authorised. */
  assert(phone_logs_in(vendor, token, false) == 0);
  ble_coordinator_status(&status);
  assert(!status.vendor_authorised);
  assert(phone_logs_in(vendor, token, true) == 0);
  ble_coordinator_status(&status);
  assert(status.vendor_authorised);
  assert(phone_disconnects(vendor) == 0);
  advance(SETTLE_MS);
  /* The session that asked for the status is gone: it stops. */
  before = notified.count;
  advance(2000);
  assert(!state.provisioning && notified.count == before);

  /* The enrollment commits the registration: provisioned, a login works and a new
   * registration is refused. */
  ble_coordinator_set_vendor_token(token);
  ble_coordinator_set_vendor_offer(BLE_VENDOR_PROVISIONED);
  advance(SETTLE_MS);
  assert(air() == BLE_ADV_VENDOR);
  vendor = phone_connects();
  assert(phone_subscribes(vendor, vendor_handles[XIAOMI_BLE_CH_TOKEN], true) == 0);
  put_le32(word, XIAOMI_BLE_REGISTER_START);
  assert(phone_writes(vendor, vendor_handles[XIAOMI_BLE_CH_CONTROL], word, 4) ==
         BLE_ATT_ERR_INSUFFICIENT_AUTHEN);
  assert(phone_logs_in(vendor, token, true) == 0);
  /* The same token again changes nothing; a session in progress keeps the token it uses. */
  ble_coordinator_set_vendor_token(token);
  ble_coordinator_set_vendor_token(NULL);
  assert(phone_logs_in(vendor, token, true) == 0);
  assert(phone_disconnects(vendor) == 0);
  advance(SETTLE_MS);
  /* Forgotten: the next session has no login. */
  vendor = phone_connects();
  put_le32(word, XIAOMI_BLE_LOGIN_START);
  assert(phone_writes(vendor, vendor_handles[XIAOMI_BLE_CH_CONTROL], word, 4) ==
         BLE_ATT_ERR_INSUFFICIENT_AUTHEN);
  /* Without the unit's public address nothing can be judged. */
  controller.address_fails = true;
  assert(phone_writes(vendor, vendor_handles[XIAOMI_BLE_CH_CONTROL], word, 4) ==
         BLE_ATT_ERR_UNLIKELY);
  controller.address_fails = false;
  assert(phone_disconnects(vendor) == 0);

  /* No Wi-Fi address for a capability that announces it: the vendor's side is off. */
  reset();
  fixture_capability = 0x1d;
  unit.wifi_fails = true;
  ble_coordinator_set_vendor_offer(BLE_VENDOR_UNPROVISIONED);
  matter_init();
  advance(RETRY_MS);
  assert(air() == BLE_ADV_NOBODY && state.vendor_failed);
}

static void failures(void) {
  share_t share;
  ble_coordinator_status_t status;

  /* No product number: the vendor's advertisement is never sent, and Matter's is never
   * interrupted for it. */
  start(BLE_VENDOR_UNPROVISIONED);
  fixture_product_id = 0;
  advance(RETRY_MS);
  assert(air() == BLE_ADV_NOBODY && op_count == 0);
  ble_coordinator_status(&status);
  assert(status.vendor_offer == BLE_VENDOR_NOTHING);
  assert(matter_advertise(false) == 0);
  share = watch(30000);
  assert(share.ms[BLE_ADV_MATTER] == 30000 && count_ops('S') == 1);
  /* Not a failure: the MCU gives its number seconds after the start, and the vendor's side
   * begins within a second of it, in the next slice of Matter's slow phase. */
  assert(!state.vendor_failed);
  unit.product = 1182;
  share = watch(RETRY_MS + 3000);
  assert(share.ms[BLE_ADV_VENDOR] != 0 && !state.vendor_failed);
  ble_coordinator_status(&status);
  assert(status.vendor_offer == BLE_VENDOR_UNPROVISIONED);

  /* The vendor's advertisement cannot be started in its slice: Matter's is back in the same
   * moment and the vendor side stays off, whatever it is told to offer. */
  start(BLE_VENDOR_UNPROVISIONED);
  assert(matter_advertise(false) == 0);
  advance(1999);
  controller.start_fails = 1;
  advance(1);
  assert(air() == BLE_ADV_MATTER);
  ble_coordinator_set_vendor_offer(BLE_VENDOR_PROVISIONED);
  share = watch(30000);
  assert(share.ms[BLE_ADV_MATTER] == 30000);
  matter_stop();
  share = watch(5000);
  assert(share.ms[BLE_ADV_NOBODY] == 5000);
  /* The same for its data and for a unit without a public address. */
  start(BLE_VENDOR_UNPROVISIONED);
  assert(matter_advertise(false) == 0);
  advance(1999);
  controller.set_data_fails = 1;
  advance(1);
  assert(air() == BLE_ADV_MATTER && state.vendor_failed);
  start(BLE_VENDOR_UNPROVISIONED);
  controller.address_fails = 1;
  advance(RETRY_MS);
  assert(air() == BLE_ADV_NOBODY && state.vendor_failed);
  assert(matter_advertise(true) == 0 && air() == BLE_ADV_MATTER);

  /* NimBLE refuses Matter's advertisement: Matter gets NimBLE's answer, as without the
   * coordinator, and is not held to be advertising. */
  start(BLE_VENDOR_UNPROVISIONED);
  controller.start_fails = 1;
  assert(matter_advertise(true) == BLE_HS_ERR_HCI_BASE + BLE_ERR_CMD_DISALLOWED);
  assert(__wrap_ble_gap_adv_active() == 0);
  assert(matter_advertise(true) == 0 && air() == BLE_ADV_MATTER);
  /* It cannot be put back after the vendor's slice: it is tried again a second later. */
  assert(matter_advertise(false) == 0);
  advance(2100);
  assert(air() == BLE_ADV_VENDOR);
  controller.start_fails = 1;
  advance(600);
  assert(air() == BLE_ADV_NOBODY && __wrap_ble_gap_adv_active() == 1);
  advance(RETRY_MS - 1);
  assert(air() == BLE_ADV_NOBODY);
  advance(1);
  assert(air() == BLE_ADV_MATTER && !state.vendor_failed);
  /* So is Matter's data after the vendor's. */
  while (air() != BLE_ADV_VENDOR)
    advance(1);
  controller.set_data_fails = 1;
  while (air() == BLE_ADV_VENDOR)
    advance(1);
  assert(air() == BLE_ADV_NOBODY);
  advance(RETRY_MS);
  assert(air() == BLE_ADV_MATTER && !state.vendor_failed);
  share = watch(27000);
  assert(share.ms[BLE_ADV_VENDOR] == 7000 && share.longest_without_matter == 700);

  /* The host is not ready: Matter's call goes to NimBLE as it is, and the timer waits. */
  start(BLE_VENDOR_UNPROVISIONED);
  controller.synced = false;
  advance(RETRY_MS * 3);
  assert(op_count == 0 && port.armed);
  assert(matter_advertise(true) == BLE_HS_ERR_HCI_BASE + BLE_ERR_CMD_DISALLOWED);
  controller.synced = true;
  advance(RETRY_MS);
  assert(air() == BLE_ADV_VENDOR);

  /* What Matter never does is refused, not guessed at. */
  ble_addr_t peer = {0};
  assert(__wrap_ble_gap_adv_start(BLE_OWN_ADDR_RANDOM, &peer, BLE_HS_FOREVER, &matter.params,
                                  matter_event, &matter.token) == BLE_HS_ENOTSUP);
  assert(__wrap_ble_gap_adv_start(BLE_OWN_ADDR_RANDOM, NULL, 1000, &matter.params, matter_event,
                                  &matter.token) == BLE_HS_ENOTSUP);
  assert(__wrap_ble_gap_adv_start(BLE_OWN_ADDR_RANDOM, NULL, BLE_HS_FOREVER, NULL, matter_event,
                                  &matter.token) == BLE_HS_ENOTSUP);
  assert(air() == BLE_ADV_VENDOR);
  /* Data NimBLE would refuse is NimBLE's to refuse. */
  assert(__wrap_ble_gap_adv_set_data(matter.advertisement, ADV_DATA_MAX + 1) == BLE_HS_EINVAL);
  assert(__wrap_ble_gap_adv_rsp_set_data(matter.advertisement, -1) == BLE_HS_EINVAL);
  assert(__wrap_ble_gap_adv_set_data(NULL, 0) == 0);
}

/* A scan response Matter sets is Matter's: the vendor's advertisement goes out without it. */
static void scan_response(void) {
  static const uint8_t response[] = {0x05, 0x09, 'T', 'E', 'S', 'T'};
  start(BLE_VENDOR_UNPROVISIONED);
  advance(RETRY_MS);
  assert(air() == BLE_ADV_VENDOR);
  /* Set while the vendor is on air: kept, not sent. */
  assert(__wrap_ble_gap_adv_rsp_set_data(response, sizeof(response)) == 0);
  assert(controller.rsp_length == 0 && count_ops('R') == 0);
  assert(matter_advertise(false) == 0);
  assert(air() == BLE_ADV_MATTER);
  /* The controller never had it: it is given before Matter's advertisement starts... */
  assert(controller.rsp_length == 0);
  assert(__wrap_ble_gap_adv_rsp_set_data(response, sizeof(response)) == 0);
  assert(controller.rsp_length == sizeof(response));
  for (int cycle = 0; cycle < 3; cycle++) {
    while (air() == BLE_ADV_MATTER)
      advance(1);
    /* ...emptied for the vendor's... */
    assert(air() == BLE_ADV_VENDOR && controller.rsp_length == 0);
    while (air() == BLE_ADV_VENDOR)
      advance(1);
    /* ...and put back with Matter's. */
    assert(air() == BLE_ADV_MATTER && controller.rsp_length == sizeof(response));
    assert(memcmp(controller.rsp, response, sizeof(response)) == 0);
  }
  /* Changed while Matter is on air: sent at once. */
  assert(__wrap_ble_gap_adv_rsp_set_data(response, 2) == 0 && controller.rsp_length == 2);
}

/* Before the stack is shut down after set-up: refused while a phone is connected, then the
 * vendor's advertisement is taken off the air, the timer stops and everything passes through. */
static void release(void) {
  ble_coordinator_status_t status;

  start(BLE_VENDOR_UNPROVISIONED);
  assert(matter_advertise(false) == 0);
  advance(2100);
  assert(air() == BLE_ADV_VENDOR);
  uint16_t vendor = phone_connects();
  assert(!ble_coordinator_release());
  ble_coordinator_status(&status);
  assert(status.engaged && status.vendor_connections == 1);
  (void)phone_disconnects(vendor);
  matter_stop();
  advance(2100);
  assert(air() == BLE_ADV_VENDOR);
  assert(ble_coordinator_release());
  assert(!controller.advertising && !port.armed && port.depth == 0);
  ble_coordinator_status(&status);
  assert(!status.engaged);
  /* A later offer, timer or Matter call changes nothing on the air the coordinator owned. */
  ble_coordinator_set_vendor_offer(BLE_VENDOR_PROVISIONED);
  ble_coordinator_timer();
  assert(!port.armed && !controller.advertising);
  assert(__wrap_ble_gap_adv_stop() == BLE_HS_EALREADY);
  /* The stack's own shutdown ends Matter's advertisement: the event that reports it must not arm
   * the timer, whose queue the shutdown is about to delete. */
  struct ble_gap_event complete = {.type = BLE_GAP_EVENT_ADV_COMPLETE};
  (void)gap_event(&complete, (void *)(uintptr_t)BLE_OWNER_MATTER);
  (void)gap_event(&complete, (void *)(uintptr_t)BLE_OWNER_VENDOR);
  assert(!port.armed && !controller.advertising);
  assert(ble_coordinator_release());
}

/* The new start's teardown (docs/SERVICE_LIFECYCLE.md, step 2): with a configured network
 * Bluetooth LE is shut down before the host ever runs, and the coordinator is released then. It
 * never engages afterwards, and nothing re-arms its timer, whatever the stack still reports. */
static void released_before_engaged(void) {
  ble_coordinator_status_t status;
  reset();
  assert(ble_coordinator_release());
  matter_init();
  ble_coordinator_status(&status);
  assert(!state.engaged && !status.engaged && !port.armed);
  ble_coordinator_set_vendor_offer(BLE_VENDOR_PROVISIONED);
  ble_coordinator_timer();
  struct ble_gap_event complete = {.type = BLE_GAP_EVENT_ADV_COMPLETE};
  (void)gap_event(&complete, (void *)(uintptr_t)BLE_OWNER_MATTER);
  (void)gap_event(&complete, (void *)(uintptr_t)BLE_OWNER_VENDOR);
  (void)__wrap_ble_gap_adv_stop();
  assert(!port.armed && !state.engaged);
}

int main(void) {
  registration();
  nothing_to_offer_changes_nothing();
  window_transitions();
  connections();
  ambiguous_connections();
  routing();
  vendor_session();
  failures();
  scan_response();
  release();
  released_before_engaged();
  for (uint32_t seed = 1; seed <= 6; seed++)
    random_walk(seed * 2654435761u, 20000);
  puts("coordinator tests passed");
  return 0;
}
