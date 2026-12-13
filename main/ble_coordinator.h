#pragma once
/* The one owner of Bluetooth LE advertising and of the routing between Matter's service and
 * the vendor's, on the single NimBLE host (docs/XIAOMI_BLE.md). Only built with
 * CONFIG_XIAOMI_BLE.
 *
 * It has no entry point Matter has to call. The linker redirects the five NimBLE functions the
 * Matter SDK advertises with, and the one it registers its service with, to this file
 * (main/CMakeLists.txt): what Matter asks for is recorded and carried out here, together with
 * the vendor's advertisement, as ble_adv_arbiter.h rules. Until Matter registers its service
 * every redirected function passes straight through. */
#include "ble_adv_arbiter.h"
#include "xiaomi_ble_net.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* What the vendor side has to offer to a phone. Any task; before or after the host started. */
void ble_coordinator_set_vendor_offer(ble_vendor_offer_t offer);
/* The vendor registration of the committed enrollment: 12 bytes, or NULL for none. One task at
 * a time; before or after the host started. */
void ble_coordinator_set_vendor_token(const uint8_t *token);

/* Hands Bluetooth LE back before the stack is shut down to free its memory (docs/XIAOMI_BLE.md,
 * "After set-up"): only while no connection of either side is open and no Wi-Fi set-up runs. On
 * true the vendor's advertisement is off the air, the timer is stopped and every redirected
 * function passes straight through until the next start; on false nothing changed. Before the
 * coordinator was engaged it is always true and keeps it from engaging. Any task. */
bool ble_coordinator_release(void);

/* For diagnostics and the host fixture. */
typedef struct {
  bool engaged;
  ble_adv_owner_t on_air;
  ble_vendor_offer_t vendor_offer; /* what is acted on: nothing after a failure */
  uint8_t matter_connections;
  uint8_t vendor_connections;
  bool vendor_authorised;
  uint32_t vendor_generation;
  uint16_t refused;
} ble_coordinator_status_t;
void ble_coordinator_status(ble_coordinator_status_t *out);

/* The platform side (ble_coordinator_port.c on the unit, the fixture on the host): a lock one
 * task may take more than once, a clock, and one timer that calls ble_coordinator_timer(). */
bool ble_coordinator_port_init(void);
void ble_coordinator_port_lock(void);
void ble_coordinator_port_unlock(void);
uint32_t ble_coordinator_port_now_ms(void);
void ble_coordinator_port_arm(uint32_t delay_ms);
void ble_coordinator_port_disarm(void);
void ble_coordinator_timer(void);
/* What the vendor's side needs of the unit: random bytes, the product and version numbers the
 * MCU gave (0 and 0 if it gave none), the firmware's version and the Wi-Fi station address. */
void ble_coordinator_port_random(void *buffer, size_t size);
void ble_coordinator_port_ble_config(uint16_t *product, uint16_t *version);
const char *ble_coordinator_port_firmware_version(void);
bool ble_coordinator_port_wifi_mac(uint8_t mac[6]);
/* A Wi-Fi set-up the phone completed in an authorised session, with the registration that
 * session holds: queued for the Wi-Fi broker, which copies both. */
void ble_coordinator_port_provision(const xiaomi_ble_net_candidate_t *candidate,
                                    const uint8_t token[12]);
void ble_coordinator_port_provision_cancel(void);
/* xiaomi_ble_net_status_t of the set-up the broker runs, IDLE when none. */
uint8_t ble_coordinator_port_provision_status(void);

#ifdef __cplusplus
}
#endif
