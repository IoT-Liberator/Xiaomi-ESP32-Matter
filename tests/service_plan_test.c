/* service_plan(): which services each state of the unit needs (docs/SERVICE_LIFECYCLE.md). */
#include "service_plan.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define MCU SERVICE_BIT(SERVICE_MCU_LINK)
#define MAT SERVICE_BIT(SERVICE_MATTER)
#define BLE SERVICE_BIT(SERVICE_BLE)
#define LAN SERVICE_BIT(SERVICE_LAN)
#define CLD SERVICE_BIT(SERVICE_CLOUD)
#define NTP SERVICE_BIT(SERVICE_SNTP)

typedef struct {
  const char *name;
  device_facts_t facts;
  device_events_t events;
  device_profile_t profile;
  uint32_t required, optional;
} row_t;

/* facts: wifi, account, token, fabric, trial;
 * events: addressed, time, window, sntp synced, rules active, time zone, seconds addressed */
static const row_t rows[] = {
    {"new unit",
     {0, 0, 0, 0, 0},
     {0, 0, 0, 0, 0, 0, 0, 0},
     DEVICE_PROFILE_CONFIGURATION,
     MCU | MAT | BLE,
     0},
    {"new unit, window",
     {0, 0, 0, 0, 0},
     {0, 0, 1, 0, 0, 0, 0, 0},
     DEVICE_PROFILE_CONFIGURATION,
     MCU | MAT | BLE,
     0},
    {"no network, a token left",
     {0, 0, 1, 0, 0},
     {1, 1, 0, 0, 0, 0, 0, 0},
     DEVICE_PROFILE_CONFIGURATION,
     MCU | MAT | BLE,
     0},
    {"network, nothing else, no address",
     {1, 0, 0, 0, 0},
     {0, 0, 0, 0, 0, 0, 0, 0},
     DEVICE_PROFILE_NETWORK,
     MCU | MAT,
     0},
    {"network and token, addressed",
     {1, 0, 1, 0, 0},
     {1, 0, 0, 0, 0, 0, 0, 0},
     DEVICE_PROFILE_NETWORK,
     MCU | MAT | LAN,
     0},
    {"matter, addressed, no time, no rules: no SNTP (a Matter OTA needs no clock)",
     {1, 0, 0, 1, 0},
     {1, 0, 0, 0, 0, 0, 120, 0},
     DEVICE_PROFILE_MATTER,
     MCU | MAT,
     0},
    {"network, window open: BLE for Matter (no fabric)",
     {1, 0, 1, 0, 0},
     {1, 0, 1, 0, 0, 0, 0, 0},
     DEVICE_PROFILE_NETWORK,
     MCU | MAT | BLE | LAN,
     0},
    {"xiaomi, before an address",
     {1, 1, 1, 0, 0},
     {0, 1, 0, 0, 0, 0, 0, 0},
     DEVICE_PROFILE_XIAOMI,
     MCU | MAT,
     0},
    {"xiaomi, address, no time: SNTP first, alone, for the login",
     {1, 1, 1, 0, 0},
     {1, 0, 0, 0, 0, 0, 0, 0},
     DEVICE_PROFILE_XIAOMI,
     MCU | MAT | NTP,
     0},
    {"xiaomi, 14 s without time: still SNTP alone",
     {1, 1, 1, 0, 0},
     {1, 0, 0, 0, 0, 0, SERVICE_SNTP_FIRST_S - 1, 0},
     DEVICE_PROFILE_XIAOMI,
     MCU | MAT | NTP,
     0},
    {"xiaomi, 15 s without time: SNTP stops, LAN starts, the Cloud waits",
     {1, 1, 1, 0, 0},
     {1, 0, 0, 0, 0, 0, SERVICE_SNTP_FIRST_S, 0},
     DEVICE_PROFILE_XIAOMI,
     MCU | MAT | LAN,
     0},
    {"xiaomi, 300 s without time: SNTP again beside LAN",
     {1, 1, 1, 0, 0},
     {1, 0, 0, 0, 0, 0, SERVICE_SNTP_RETRY_S, 0},
     DEVICE_PROFILE_XIAOMI,
     MCU | MAT | LAN | NTP,
     0},
    {"xiaomi, the time came during the first window: LAN and Cloud at once",
     {1, 1, 1, 0, 0},
     {1, 1, 0, 0, 0, 0, 3, 0},
     DEVICE_PROFILE_XIAOMI,
     MCU | MAT | LAN | CLD,
     0},
    {"xiaomi, no time, SNTP already synced once",
     {1, 1, 1, 0, 0},
     {1, 0, 0, 1, 0, 0, 0, 0},
     DEVICE_PROFILE_XIAOMI,
     MCU | MAT | LAN,
     0},
    {"xiaomi, no address: no SNTP",
     {1, 1, 1, 0, 0},
     {0, 0, 0, 0, 0, 0, 0, 0},
     DEVICE_PROFILE_XIAOMI,
     MCU | MAT,
     0},
    {"matter, rules, zone, just addressed: SNTP first, LAN after it",
     {1, 0, 1, 1, 0},
     {1, 0, 0, 0, 1, 1, 0, 0},
     DEVICE_PROFILE_MATTER,
     MCU | MAT | NTP,
     0},
    {"matter, rules, zone, 60 s without UTC: between windows",
     {1, 0, 1, 1, 0},
     {1, 0, 0, 0, 1, 1, 60, 0},
     DEVICE_PROFILE_MATTER,
     MCU | MAT | LAN,
     0},
    {"matter, rules, no zone",
     {1, 0, 1, 1, 0},
     {1, 0, 0, 0, 1, 0, 600, 0},
     DEVICE_PROFILE_MATTER,
     MCU | MAT | LAN,
     0},
    {"matter, no rule active",
     {1, 0, 1, 1, 0},
     {1, 0, 0, 0, 0, 1, 600, 0},
     DEVICE_PROFILE_MATTER,
     MCU | MAT | LAN,
     0},
    {"matter, rules, UTC from the controller",
     {1, 0, 1, 1, 0},
     {1, 1, 0, 0, 1, 1, 600, 0},
     DEVICE_PROFILE_MATTER,
     MCU | MAT | LAN,
     0},
    {"matter, rules, after the first SNTP sync",
     {1, 0, 1, 1, 0},
     {1, 0, 0, 1, 1, 1, 600, 0},
     DEVICE_PROFILE_MATTER,
     MCU | MAT | LAN,
     0},
    {"network only, rules: never SNTP",
     {1, 0, 1, 0, 0},
     {1, 0, 0, 0, 1, 1, 600, 0},
     DEVICE_PROFILE_NETWORK,
     MCU | MAT | LAN,
     0},
    {"configuration, rules: never SNTP",
     {0, 0, 0, 0, 0},
     {1, 0, 0, 0, 1, 1, 600, 0},
     DEVICE_PROFILE_CONFIGURATION,
     MCU | MAT | BLE,
     0},
    {"xiaomi, online",
     {1, 1, 1, 0, 0},
     {1, 1, 0, 0, 0, 0, 0, 0},
     DEVICE_PROFILE_XIAOMI,
     MCU | MAT | LAN | CLD,
     0},
    {"xiaomi, window open: BLE for Matter (no fabric)",
     {1, 1, 1, 0, 0},
     {1, 1, 1, 0, 0, 0, 0, 0},
     DEVICE_PROFILE_XIAOMI,
     MCU | MAT | BLE | LAN | CLD,
     0},
    {"xiaomi account without token",
     {1, 1, 0, 0, 0},
     {1, 1, 0, 0, 0, 0, 0, 0},
     DEVICE_PROFILE_XIAOMI,
     MCU | MAT,
     0},
    {"xiaomi, rules, just addressed, no token",
     {1, 1, 0, 0, 0},
     {1, 0, 0, 0, 1, 1, 0, 0},
     DEVICE_PROFILE_XIAOMI,
     MCU | MAT | NTP,
     0},
    {"matter, online",
     {1, 0, 1, 1, 0},
     {1, 1, 0, 0, 0, 0, 0, 0},
     DEVICE_PROFILE_MATTER,
     MCU | MAT | LAN,
     0},
    {"matter, window open: no BLE (a fabric)",
     {1, 0, 1, 1, 0},
     {1, 1, 1, 0, 0, 0, 0, 0},
     DEVICE_PROFILE_MATTER,
     MCU | MAT | LAN,
     0},
    {"matter, no token",
     {1, 0, 0, 1, 0},
     {1, 1, 0, 0, 0, 0, 0, 0},
     DEVICE_PROFILE_MATTER,
     MCU | MAT,
     0},
    {"both, online",
     {1, 1, 1, 1, 0},
     {1, 1, 0, 0, 0, 0, 0, 0},
     DEVICE_PROFILE_BOTH,
     MCU | MAT | LAN | CLD,
     0},
    {"both, address lost",
     {1, 1, 1, 1, 0},
     {0, 1, 0, 0, 0, 0, 0, 0},
     DEVICE_PROFILE_BOTH,
     MCU | MAT,
     0},
    {"both, no time yet: SNTP first, alone, for the login",
     {1, 1, 1, 1, 0},
     {1, 0, 0, 0, 0, 0, 0, 0},
     DEVICE_PROFILE_BOTH,
     MCU | MAT | NTP,
     0},
    {"both, on trial",
     {1, 1, 1, 1, 1},
     {1, 1, 0, 0, 0, 0, 0, 0},
     DEVICE_PROFILE_BOTH,
     MCU | MAT | LAN | CLD,
     0},
    {"both, online, fail-safe armed: LAN and Cloud give way",
     {1, 1, 1, 1, 0},
     {1, 1, 0, 0, 0, 0, 600, 1},
     DEVICE_PROFILE_BOTH,
     MCU | MAT,
     0},
    {"both, online, fail-safe disarmed: LAN and Cloud again",
     {1, 1, 1, 1, 0},
     {1, 1, 0, 0, 0, 0, 600, 0},
     DEVICE_PROFILE_BOTH,
     MCU | MAT | LAN | CLD,
     0},
    {"network, window, fail-safe armed: BLE kept, LAN gives way",
     {1, 0, 1, 0, 0},
     {1, 0, 1, 0, 0, 0, 600, 1},
     DEVICE_PROFILE_NETWORK,
     MCU | MAT | BLE,
     0},
    {"fabric without network",
     {0, 0, 0, 1, 0},
     {0, 0, 0, 0, 0, 0, 0, 0},
     DEVICE_PROFILE_CONFIGURATION,
     MCU | MAT | BLE,
     0},
};

static void table(void) {
  for (size_t i = 0; i < sizeof rows / sizeof rows[0]; ++i) {
    const row_t *row = &rows[i];
    service_plan_t plan = service_plan(&row->facts, &row->events);
    if (plan.profile != row->profile || plan.required != row->required ||
        plan.optional != row->optional) {
      fprintf(stderr, "%s: profile %d required %x optional %x\n", row->name, (int)plan.profile,
              (unsigned)plan.required, (unsigned)plan.optional);
      assert(0);
    }
    /* Optional never repeats what is required. */
    assert(!(plan.required & plan.optional));
  }
}

/* Over every combination: the MCU and Matter always run, BLE is required without a network and,
 * on a unit without a fabric, while a commissioning window is open; the Cloud never runs without the LAN service's conditions. */
static void invariants(void) {
  static const uint32_t waits[] = {0,
                                   SERVICE_SNTP_FIRST_S - 1,
                                   SERVICE_SNTP_FIRST_S,
                                   SERVICE_SNTP_RETRY_S - 1,
                                   SERVICE_SNTP_RETRY_S,
                                   SERVICE_SNTP_RETRY_S + SERVICE_SNTP_FIRST_S - 1,
                                   SERVICE_SNTP_RETRY_S + SERVICE_SNTP_FIRST_S,
                                   3600};
  for (unsigned bits = 0; bits < 4096; ++bits)
    for (size_t w = 0; w < sizeof waits / sizeof waits[0]; ++w) {
      device_facts_t f = {bits & 1, bits & 2, bits & 4, bits & 8, bits & 16};
      device_events_t e = {bits & 32,  bits & 64,   bits & 128, bits & 256,
                           bits & 512, bits & 1024, waits[w],   bits & 2048};
      service_plan_t plan = service_plan(&f, &e);
      /* A commissioner at work gets the memory: no LAN service, no Cloud. */
      if (e.fail_safe)
        assert(!(plan.required & (LAN | CLD)));
      /* SNTP: never with a valid clock, after a sync, without an address, or on a unit with
       * neither a fabric nor an account. */
      if (plan.required & NTP) {
        assert(!e.time_valid && !e.sntp_synced && e.addressed && f.wifi_configured);
        assert(f.fabric || f.xiaomi_account);
        /* Only in its windows, and alone with Matter in the first one. */
        assert(e.addressed_s % SERVICE_SNTP_RETRY_S < SERVICE_SNTP_FIRST_S);
        assert(e.addressed_s >= SERVICE_SNTP_FIRST_S || !(plan.required & LAN));
      }
      /* A token on the network without SNTP in its first window: the LAN service runs. */
      if (f.wifi_configured && f.lan_token && e.addressed && !(plan.required & NTP) &&
          !e.fail_safe)
        assert(plan.required & LAN);
      /* The Cloud never waits on SNTP and runs with it: one replaces the other. */
      assert(!((plan.required & NTP) && (plan.required & CLD)));
      assert((plan.required & (MCU | MAT)) == (MCU | MAT));
      assert(!!(plan.required & BLE) == (!f.wifi_configured || (!f.fabric && e.matter_window)));
      assert(!(plan.required & CLD) || (plan.required & LAN));
      assert(!(plan.required & LAN) || (f.wifi_configured && e.addressed));
      assert(!plan.optional); /* none since step 2: BLE cannot come back without a restart */
    }
}

/* Bluetooth LE at a start and its stop (owner's decision of 2026-12-09): fabric or not, window
 * open or closed, network configured or not, a connection left or not. */
static void ble_window(void) {
  static const int32_t quiet[] = {-1, 0, 100, SERVICE_BLE_QUIET_MS - 1, SERVICE_BLE_QUIET_MS,
                                  60000};
  for (unsigned bits = 0; bits < 32; ++bits) {
    bool network = bits & 1, fabric = bits & 2, window = bits & 4, connected = bits & 8,
         fail_safe = bits & 16;
    service_ble_boot_t boot = service_ble_boot(network, fabric);
    assert(boot == (!network ? SERVICE_BLE_ON : fabric ? SERVICE_BLE_OFF : SERVICE_BLE_WINDOW));
    for (size_t q = 0; q < sizeof quiet / sizeof quiet[0]; ++q) {
      /* Nothing started at boot or kept for configuration is ever stopped at a window's close. */
      assert(service_ble_stop(SERVICE_BLE_ON, fabric, window, connected, fail_safe, quiet[q]) ==
             SERVICE_BLE_KEEP);
      assert(service_ble_stop(SERVICE_BLE_OFF, fabric, window, connected, fail_safe, quiet[q]) ==
             SERVICE_BLE_KEEP);
      /* Kept for windows: once a fabric is there, the window closed, no connection in the stack
       * and no fail-safe armed, advertising goes off first; the shutdown comes 5 s later. A
       * connection or a fail-safe at any point cancels (KEEP). */
      service_ble_step_t step =
          service_ble_stop(SERVICE_BLE_WINDOW, fabric, window, connected, fail_safe, quiet[q]);
      if (!fabric || window || connected || fail_safe)
        assert(step == SERVICE_BLE_KEEP);
      else if (quiet[q] < 0)
        assert(step == SERVICE_BLE_QUIET);
      else
        assert(step == (quiet[q] >= (int32_t)SERVICE_BLE_QUIET_MS ? SERVICE_BLE_SHUTDOWN
                                                                  : SERVICE_BLE_WAIT));
    }
    /* The plan names it for a unit without a fabric exactly while its window is open. */
    device_facts_t f = {network, 0, 0, fabric, 0};
    device_events_t e = {0, 0, window, 0, 0, 0, 0, 0};
    service_plan_t plan = service_plan(&f, &e);
    assert(!!(plan.required & BLE) == (!network || (!fabric && window)));
  }
}

static void names(void) {
  char text[48];
  service_plan_names(MCU | MAT | LAN, text, sizeof text);
  assert(!strcmp(text, "mcu_link,matter,lan"));
  service_plan_names(0, text, sizeof text);
  assert(!strcmp(text, "-"));
  service_plan_names(LAN | NTP, text, sizeof text);
  assert(!strcmp(text, "lan,sntp"));
  service_plan_names(MCU | MAT | BLE | LAN | CLD, text, 12);
  assert(!strcmp(text, "mcu_link"));
  assert(!strcmp(device_profile_name(DEVICE_PROFILE_BOTH), "matter+xiaomi"));
  assert(!strcmp(service_name(SERVICE_COUNT), "?"));
}

int main(void) {
  table();
  ble_window();
  invariants();
  names();
  puts("service plan tests passed");
}
