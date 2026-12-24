#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
// Local boot recovery and station startup completed; does not require IP or Cloud.
bool wifi_broker_boot_ready(void);
// A Wi-Fi network is configured.
bool wifi_broker_network_configured(void);
// The station is associated with the configured network and has an IPv4 address.
bool wifi_broker_station_addressed(void);
// CHIP task only, after the calling Matter command was authorized. Returns the primary miIO LAN
// token already stored in NVRAM, or creates one once and persists it before returning. Cloud
// account state and an existing token are never changed. Clears `out` on failure.
bool wifi_broker_get_or_provision_lan_token(uint8_t out[16]);
// Xiaomi's Wi-Fi set-up over Bluetooth LE (main/xiaomi_ble_net.h), from the NimBLE host: queued
// for the CHIP task, which copies the candidate and the registration it came with. Admitted only
// on a unit without a network, a fabric or another transaction in progress.
struct xiaomi_ble_net_candidate;
void threeh_wifi_xiaomi_start(const struct xiaomi_ble_net_candidate *candidate,
                              const uint8_t registration[12]);
void threeh_wifi_xiaomi_cancel(void);
// xiaomi_ble_net_status_t of the latest set-up; 6 (idle) before the first.
uint8_t threeh_wifi_xiaomi_status(void);
// The Cloud's unbind: forgets the Xiaomi account, the Cloud switch, the BLE registration and the
// time offset of the committed state; keeps the network, the LAN token and the region. Waits up
// to 2 s for the CHIP task. False while a transaction is open or when nothing was written.
bool wifi_broker_forget_account(void);
// The Xiaomi account over the LAN, named by the holder of the token. Journal only: the restart
// that the caller schedules applies it. Waits up to 2 s for the CHIP task.
typedef enum {
  WIFI_BROKER_ACCOUNT_SET,
  WIFI_BROKER_ACCOUNT_REGION, // no such Cloud region in this image
  WIFI_BROKER_ACCOUNT_BUSY,   // a transaction is open, or nothing was written
} wifi_broker_account_t;
wifi_broker_account_t wifi_broker_set_account(uint64_t account, const char region[2],
                                              int32_t gmt_offset);
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
// CHIP task only. A settled boot snapshot or a commit establishes ownership.
// A provisional AddNOC alone must never authorize clearing a station.
void wifi_broker_rvc_fabrics_changed(bool committed, unsigned count);
// Read under the CHIP stack lock to stop periodic polls while the UART queue drains.
bool wifi_broker_rvc_restart_pending(void);
bool rvc_schedule_wifi_restart(void);
#endif
#ifdef __cplusplus
}
#endif
