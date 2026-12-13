#pragma once
/* Bluetooth LE in the configuration profile, and for Matter's commissioning windows on a unit
 * with a network and no fabric (docs/SERVICE_LIFECYCLE.md, step 2). */
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Called by the Wi-Fi broker's boot (main/wifi_broker_platform.cpp) on the CHIP stack's start,
 * after the BLE manager's own start and before the CHIP task runs: with a configured network and
 * a stored fabric the NimBLE host and the controller are never started. */
void threeh_ble_boot(bool network_configured);
/* After esp_matter::start(): gives the controller's and the host's memory to the heap when
 * Bluetooth LE was left off. From then on only a restart brings it back. */
void ble_policy_release(void);
/* On the CHIP task, at every look at the commissioning window: a unit started with a network
 * and no fabric stops Bluetooth LE for good, and gives its memory to the heap, once it has a
 * fabric, its window is closed, the NimBLE host holds no connection and no fail-safe is armed;
 * advertising goes off first and the shutdown follows 5 s later (service_ble_stop()). */
void ble_policy_window(bool window_open, bool fabric);
/* Bluetooth LE is off in this start (left off, or stopped). Any task. */
bool ble_policy_off(void);
/* A commissioner is at work, as of the last look at the window: a fail-safe is armed or a peer
 * is connected over Bluetooth LE (PASE runs before the fail-safe). The Xiaomi cloud starts no
 * TLS handshake meanwhile, and gives up one under way: their memory peaks would overlap
 * (docs/SERVICE_LIFECYCLE.md, step 5). Any task. */
bool ble_policy_commissioning(void);
/* A commissioning fail-safe is armed, as of the last look at the window. While it is, the LAN
 * service and the Cloud are stopped (owner's decision of 2026-12-09); they start again when it
 * is disarmed, by success or by expiry. Any task. */
bool ble_policy_fail_safe(void);
#ifdef __cplusplus
}
#endif
