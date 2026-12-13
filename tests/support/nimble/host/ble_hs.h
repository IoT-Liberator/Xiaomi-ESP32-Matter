#pragma once
/* A stand-in for the part of NimBLE's host interface main/ble_coordinator.c uses, for the host
 * fixture (tests/ble_coordinator_test.c). Names, types and values are NimBLE's; the functions
 * are implemented by the fixture. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BLE_HS_FOREVER INT32_MAX
#define BLE_HS_CONN_HANDLE_NONE 0xffff
#define BLE_HS_EALREADY 2
#define BLE_HS_EINVAL 3
#define BLE_HS_ENOTSUP 8
#define BLE_HS_ENOADDR 21
#define BLE_HS_ERR_HCI_BASE 0x200
#define BLE_ERR_CMD_DISALLOWED 0x0c
#define BLE_ERR_REM_USER_CONN_TERM 0x13

#define BLE_ADDR_PUBLIC 0x00
#define BLE_OWN_ADDR_PUBLIC 0x00
#define BLE_OWN_ADDR_RANDOM 0x01
typedef struct {
  uint8_t type;
  uint8_t val[6];
} ble_addr_t;

#define BLE_UUID_TYPE_16 16
#define BLE_UUID_TYPE_128 128
typedef struct {
  uint8_t type;
} ble_uuid_t;
typedef struct {
  ble_uuid_t u;
  uint16_t value;
} ble_uuid16_t;
typedef struct {
  ble_uuid_t u;
  uint8_t value[16];
} ble_uuid128_t;
#define BLE_UUID16_INIT(uuid16)                                                                    \
  {                                                                                                \
      .u = {.type = BLE_UUID_TYPE_16},                                                             \
      .value = (uuid16),                                                                           \
  }
uint16_t ble_uuid_u16(const ble_uuid_t *uuid);

#define BLE_HS_ENOMEM 6
struct os_mbuf {
  const uint8_t *data;
  uint16_t length;
  uint8_t storage[32]; /* what is appended */
};
#define OS_MBUF_PKTLEN(om) ((om)->length)
int ble_hs_mbuf_to_flat(const struct os_mbuf *om, void *flat, uint16_t max_len,
                        uint16_t *out_copy_len);
int os_mbuf_append(struct os_mbuf *om, const void *data, uint16_t len);
struct os_mbuf *ble_hs_mbuf_from_flat(const void *buf, uint16_t len);

#define BLE_GAP_EVENT_CONNECT 0
#define BLE_GAP_EVENT_DISCONNECT 1
#define BLE_GAP_EVENT_CONN_UPDATE 3
#define BLE_GAP_EVENT_ADV_COMPLETE 9
#define BLE_GAP_EVENT_NOTIFY_TX 13
#define BLE_GAP_EVENT_SUBSCRIBE 14
#define BLE_GAP_EVENT_MTU 15
#define BLE_GAP_CONN_MODE_NON 0
#define BLE_GAP_CONN_MODE_UND 2
#define BLE_GAP_DISC_MODE_GEN 2

struct ble_gap_adv_params {
  uint8_t conn_mode;
  uint8_t disc_mode;
  uint16_t itvl_min;
  uint16_t itvl_max;
  uint8_t channel_map;
  uint8_t filter_policy;
  uint8_t high_duty_cycle : 1;
};
struct ble_gap_conn_desc {
  uint16_t conn_handle;
};
struct ble_gap_event {
  uint8_t type;
  union {
    struct {
      int status;
      uint16_t conn_handle;
    } connect;
    struct {
      int reason;
      struct ble_gap_conn_desc conn;
    } disconnect;
    struct {
      uint16_t conn_handle;
      uint16_t attr_handle;
      uint8_t reason;
      uint8_t prev_notify : 1;
      uint8_t cur_notify : 1;
      uint8_t prev_indicate : 1;
      uint8_t cur_indicate : 1;
    } subscribe;
    struct {
      int status;
      uint16_t conn_handle;
      uint16_t attr_handle;
      uint8_t indication : 1;
    } notify_tx;
    struct {
      uint16_t conn_handle;
      uint16_t channel_id;
      uint16_t value;
    } mtu;
  };
};
typedef int ble_gap_event_fn(struct ble_gap_event *event, void *arg);

int ble_gap_adv_start(uint8_t own_addr_type, const ble_addr_t *direct_addr, int32_t duration_ms,
                      const struct ble_gap_adv_params *adv_params, ble_gap_event_fn *cb,
                      void *cb_arg);
int ble_gap_adv_stop(void);
int ble_gap_adv_active(void);
int ble_gap_adv_set_data(const uint8_t *data, int data_len);
int ble_gap_adv_rsp_set_data(const uint8_t *data, int data_len);
int ble_gap_terminate(uint16_t conn_handle, uint8_t hci_reason);
int ble_hs_id_copy_addr(uint8_t id_addr_type, uint8_t *out_id_addr, int *out_is_nrpa);
int ble_hs_synced(void);

#define BLE_GATT_ACCESS_OP_READ_CHR 0
#define BLE_GATT_ACCESS_OP_WRITE_CHR 1
#define BLE_GATT_ACCESS_OP_READ_DSC 2
#define BLE_GATT_ACCESS_OP_WRITE_DSC 3
#define BLE_GATT_CHR_F_READ 0x00000002
#define BLE_GATT_CHR_F_WRITE_NO_RSP 0x00000004
#define BLE_GATT_CHR_F_WRITE 0x00000008
#define BLE_GATT_CHR_F_NOTIFY 0x00000010
#define BLE_GATT_CHR_F_INDICATE 0x00000020
#define BLE_GATT_SVC_TYPE_PRIMARY 1
#define BLE_ATT_ERR_READ_NOT_PERMITTED 0x02
#define BLE_ATT_ERR_WRITE_NOT_PERMITTED 0x03
#define BLE_ATT_ERR_INSUFFICIENT_AUTHEN 0x05
#define BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN 0x0d
#define BLE_ATT_ERR_UNLIKELY 0x0e
#define BLE_ATT_ERR_INSUFFICIENT_RES 0x11

struct ble_gatt_access_ctxt;
typedef int ble_gatt_access_fn(uint16_t conn_handle, uint16_t attr_handle,
                               struct ble_gatt_access_ctxt *ctxt, void *arg);
typedef uint32_t ble_gatt_chr_flags;
struct ble_gatt_dsc_def;
struct ble_gatt_cpfd;
struct ble_gatt_chr_def {
  const ble_uuid_t *uuid;
  ble_gatt_access_fn *access_cb;
  void *arg;
  struct ble_gatt_dsc_def *descriptors;
  ble_gatt_chr_flags flags;
  uint8_t min_key_size;
  uint16_t *val_handle;
  struct ble_gatt_cpfd *cpfd;
};
struct ble_gatt_svc_def {
  uint8_t type;
  const ble_uuid_t *uuid;
  const struct ble_gatt_svc_def **includes;
  const struct ble_gatt_chr_def *characteristics;
};
struct ble_gatt_access_ctxt {
  uint8_t op;
  struct os_mbuf *om;
  union {
    const struct ble_gatt_chr_def *chr;
    const struct ble_gatt_dsc_def *dsc;
  };
};
int ble_gatts_add_svcs(const struct ble_gatt_svc_def *svcs);
int ble_gatts_count_cfg(const struct ble_gatt_svc_def *defs);
int ble_gatts_notify_custom(uint16_t conn_handle, uint16_t att_handle, struct os_mbuf *om);
