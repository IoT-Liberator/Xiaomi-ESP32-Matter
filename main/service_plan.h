#pragma once
/* Which services the unit needs, from what it knows about itself (docs/SERVICE_LIFECYCLE.md).
 *
 * device_facts_t is what persists across a restart: the network, the Xiaomi enrollment, the Matter
 * fabrics, whether this image is on trial. device_events_t is what this start has seen since: an
 * address, a valid time, an open commissioning window. service_plan() is a pure function of both;
 * service_manager (a later step) is the only caller of the services' start and stop. Until then
 * the plan is computed and logged, and changes nothing. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  bool wifi_configured; /* the broker's committed state holds a network */
  bool xiaomi_account;  /* an account is bound and the Cloud is switched on */
  bool lan_token;       /* a LAN token is stored */
  bool fabric;          /* at least one Matter fabric */
  bool trial;           /* the running image is on trial (main/boot_health.h) */
} device_facts_t;

typedef struct {
  bool addressed;     /* the station is associated and has an IPv4 address */
  bool time_valid;    /* the wall clock is valid, from whatever source sets it today */
  bool matter_window; /* a Matter commissioning window is open */
  /* For SNTP, the clock's last resort (docs/SERVICE_LIFECYCLE.md, "Time"): */
  bool sntp_synced;     /* SNTP has set the clock once in this start: it is not needed again */
  bool rules_active;    /* a schedule or a curve rule is active and needs the wall clock */
  bool timezone_known;  /* the rules have a time zone to apply */
  uint32_t addressed_s; /* seconds the station has held its address */
  bool fail_safe;       /* a commissioning fail-safe is armed */
} device_events_t;

/* SNTP comes first once the station is addressed, alone with Matter (owner's decision of
 * 2026-12-09): for at most SERVICE_SNTP_FIRST_S seconds, and the MIIO LAN service and the Cloud
 * start after it, so that their peaks do not meet SNTP's and the Cloud's TLS has the time. A
 * consumer still without time tries again for as long every SERVICE_SNTP_RETRY_S seconds. */
/* Allow a second query after lwIP's receive timeout. IPv4 picks a server immediately.
 * On an IPv6-only link DHCPv6 server discovery may still precede the fallback query. */
#define SERVICE_SNTP_FIRST_S 30u
#define SERVICE_SNTP_RETRY_S 300u

/* What the unit is for, from the persisted facts alone. */
typedef enum {
  DEVICE_PROFILE_CONFIGURATION, /* no network: waits to be set up, over Bluetooth LE */
  DEVICE_PROFILE_NETWORK,       /* a network, neither a fabric nor a Xiaomi account */
  DEVICE_PROFILE_XIAOMI,        /* a Xiaomi account, no fabric */
  DEVICE_PROFILE_MATTER,        /* a fabric, no Xiaomi account */
  DEVICE_PROFILE_BOTH,          /* a fabric and a Xiaomi account */
} device_profile_t;

typedef enum {
  SERVICE_MCU_LINK, /* the MCU's UART */
  SERVICE_MATTER,   /* the Matter stack, on the network or waiting for commissioning */
  SERVICE_BLE,      /* the NimBLE host: Matter's and the vendor's set-up over Bluetooth LE */
  SERVICE_LAN,      /* MIIO on the LAN */
  SERVICE_CLOUD,    /* the Xiaomi Cloud session */
  SERVICE_SNTP,     /* SNTP, in bounded windows while a consumer needs a time nobody gave */
  SERVICE_COUNT,
} service_id_t;

#define SERVICE_BIT(id) (1u << (id))

typedef struct {
  device_profile_t profile;
  uint32_t required; /* SERVICE_BIT()s that must run */
  uint32_t optional; /* SERVICE_BIT()s welcome if they fit; never required */
} service_plan_t;

/* Bluetooth LE at a start (owner's decision of 2026-12-09, docs/SERVICE_LIFECYCLE.md, step 2):
 * on without a network; kept for Matter's commissioning windows on a unit with a network and no
 * fabric; off, its memory given to the heap, with a fabric. */
typedef enum {
  SERVICE_BLE_ON,     /* the configuration profile */
  SERVICE_BLE_WINDOW, /* a network and no fabric: advertised only while a window is open */
  SERVICE_BLE_OFF,    /* a network and a fabric */
} service_ble_boot_t;
service_ble_boot_t service_ble_boot(bool wifi_configured, bool fabric);
/* A unit started with SERVICE_BLE_WINDOW stops Bluetooth LE for good in this start once it has a
 * fabric, its window is closed, no Bluetooth LE connection exists in the stack (not only in
 * CHIPoBLE's count) and no fail-safe is armed (a commissioner adds a second fabric through a
 * window the first one opens). It stops in two steps: advertising off, then, SERVICE_BLE_QUIET_MS
 * later and with all of that still true, the shutdown. A peer that connected while the shutdown
 * started left a timer armed on a freed pool (LoadProhibited, found on the Dormitor unit). */
typedef enum {
  SERVICE_BLE_KEEP,     /* a condition is not met: cancel a quiet step, if any */
  SERVICE_BLE_QUIET,    /* turn advertising off and wait */
  SERVICE_BLE_WAIT,     /* quiet, not long enough yet */
  SERVICE_BLE_SHUTDOWN, /* shut the host and the controller down, then free their memory */
} service_ble_step_t;
#define SERVICE_BLE_QUIET_MS 5000u
/* quiet_ms: how long advertising has been off by an earlier SERVICE_BLE_QUIET; negative when it
 * was not turned off (or was cancelled). */
service_ble_step_t service_ble_stop(service_ble_boot_t boot, bool fabric, bool window_open,
                                    bool connected, bool fail_safe, int32_t quiet_ms);

device_profile_t device_profile(const device_facts_t *facts);
service_plan_t service_plan(const device_facts_t *facts, const device_events_t *events);

const char *device_profile_name(device_profile_t profile);
const char *service_name(service_id_t id);
/* "mcu_link,matter,lan" for a set of SERVICE_BIT()s; "-" for none. */
void service_plan_names(uint32_t services, char *out, size_t size);

#ifdef __cplusplus
}
#endif
