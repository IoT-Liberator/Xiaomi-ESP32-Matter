/* service_manager_apply(): starts what is required, stops what is not, retries a failed start. */
#include "service_manager.h"
#include "service_plan.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static struct {
  bool running, fail, slow_stop, stop_asked;
  unsigned starts, stops;
} fake[SERVICE_COUNT];
static char order[64];
static size_t order_len;

static void note(char c) {
  if (order_len + 1 < sizeof order)
    order[order_len++] = c, order[order_len] = 0;
}
#define FAKE(id)                                                                                   \
  static bool start_##id(void) {                                                                   \
    ++fake[id].starts;                                                                             \
    note('S');                                                                                     \
    if (fake[id].fail)                                                                             \
      return false;                                                                                \
    fake[id].running = true;                                                                       \
    return true;                                                                                   \
  }                                                                                                \
  static void stop_##id(void) {                                                                    \
    ++fake[id].stops;                                                                              \
    note('s');                                                                                     \
    fake[id].stop_asked = true;                                                                    \
    if (!fake[id].slow_stop)                                                                       \
      fake[id].running = false;                                                                    \
  }                                                                                                \
  static bool running_##id(void) { return fake[id].running; }
FAKE(SERVICE_LAN)
FAKE(SERVICE_CLOUD)
FAKE(SERVICE_SNTP)

#define LAN SERVICE_BIT(SERVICE_LAN)
#define CLD SERVICE_BIT(SERVICE_CLOUD)
#define NTP SERVICE_BIT(SERVICE_SNTP)

static service_manager_t manager(void) {
  service_manager_t m;
  memset(&m, 0, sizeof m);
  memset(fake, 0, sizeof fake);
  order_len = 0;
  order[0] = 0;
  m.ops[SERVICE_LAN] = (service_ops_t){start_SERVICE_LAN, stop_SERVICE_LAN, running_SERVICE_LAN};
  m.ops[SERVICE_CLOUD] =
      (service_ops_t){start_SERVICE_CLOUD, stop_SERVICE_CLOUD, running_SERVICE_CLOUD};
  m.ops[SERVICE_SNTP] = (service_ops_t){start_SERVICE_SNTP, stop_SERVICE_SNTP, running_SERVICE_SNTP};
  return m;
}

int main(void) {
  /* Unmanaged services (MCU link, Matter, BLE) are never touched or reported. */
  service_manager_t m = manager();
  uint32_t all = SERVICE_BIT(SERVICE_MCU_LINK) | SERVICE_BIT(SERVICE_MATTER) |
                 SERVICE_BIT(SERVICE_BLE);
  assert(service_manager_apply(&m, all, 0) == 0);
  assert(!fake[SERVICE_LAN].starts);

  /* Started once, kept running without a second start. */
  assert(service_manager_apply(&m, LAN, 0) == LAN);
  assert(service_manager_apply(&m, LAN, 1) == LAN);
  assert(fake[SERVICE_LAN].starts == 1);

  /* The address goes: LAN stops. It comes back: LAN starts again. */
  assert(service_manager_apply(&m, 0, 2) == 0 && fake[SERVICE_LAN].stops == 1);
  assert(service_manager_apply(&m, 0, 3) == 0 && fake[SERVICE_LAN].stops == 1);
  assert(service_manager_apply(&m, LAN, 4) == LAN && fake[SERVICE_LAN].starts == 2);

  /* Stops come before starts in the same turn: SNTP gives way to the Cloud. */
  m = manager();
  assert(service_manager_apply(&m, LAN | NTP, 0) == (LAN | NTP));
  order_len = 0;
  assert(service_manager_apply(&m, LAN | CLD, 1) == (LAN | CLD));
  assert(!strcmp(order, "sS"));

  /* A slow stop: shown running until done, not stopped twice... */
  m = manager();
  fake[SERVICE_CLOUD].slow_stop = true;
  assert(service_manager_apply(&m, CLD, 0) == CLD);
  assert(service_manager_apply(&m, 0, 1) == CLD && fake[SERVICE_CLOUD].stops == 1);
  /* ...asked again while it still runs (a harmless repeat), and not restarted while stopping. */
  assert(service_manager_apply(&m, CLD, 2) == CLD && fake[SERVICE_CLOUD].starts == 1);
  fake[SERVICE_CLOUD].running = false;
  assert(service_manager_apply(&m, CLD, 3) == CLD && fake[SERVICE_CLOUD].starts == 2);

  /* A failed start is retried after SERVICE_RETRY_S, not on every turn. */
  m = manager();
  fake[SERVICE_LAN].fail = true;
  assert(service_manager_apply(&m, LAN, 10) == 0 && fake[SERVICE_LAN].starts == 1);
  assert(service_manager_apply(&m, LAN, 11) == 0 && fake[SERVICE_LAN].starts == 1);
  assert(service_manager_apply(&m, LAN, 10 + SERVICE_RETRY_S) == 0 && fake[SERVICE_LAN].starts == 2);
  fake[SERVICE_LAN].fail = false;
  assert(service_manager_apply(&m, LAN, 11 + SERVICE_RETRY_S) == 0);
  assert(service_manager_apply(&m, LAN, 10 + 2 * SERVICE_RETRY_S) == LAN);
  /* No longer required: the failure is forgotten, a new requirement starts at once. */
  fake[SERVICE_LAN].fail = true;
  m.failed = LAN;
  m.retry_at[SERVICE_LAN] = 1000;
  fake[SERVICE_LAN].running = false;
  assert(service_manager_apply(&m, 0, 50) == 0 && !(m.failed & LAN));
  fake[SERVICE_LAN].fail = false;
  assert(service_manager_apply(&m, LAN, 51) == LAN);

  /* The retry time across the counter's wrap. */
  m = manager();
  fake[SERVICE_SNTP].fail = true;
  assert(service_manager_apply(&m, NTP, 0xfffffffeu) == 0);
  fake[SERVICE_SNTP].fail = false;
  assert(service_manager_apply(&m, NTP, 0xffffffffu) == 0);
  assert(service_manager_apply(&m, NTP, SERVICE_RETRY_S - 2) == NTP);

  /* A commissioning fail-safe through the plan (owner's decision of 2026-12-09): LAN and the
   * Cloud stop when it is armed and start again at once when it is disarmed, whether it ended by
   * success or by expiry; SNTP and the unmanaged services are not touched. */
  {
    m = manager();
    device_facts_t f = {1, 1, 1, 1, 0};
    device_events_t e = {1, 1, 0, 0, 0, 0, 600, 0};
    for (int ending = 0; ending < 2; ++ending) {
      e.fail_safe = false;
      assert(service_manager_apply(&m, service_plan(&f, &e).required, 100) == (LAN | CLD));
      unsigned lan_stops = fake[SERVICE_LAN].stops, cloud_stops = fake[SERVICE_CLOUD].stops;
      e.fail_safe = true; /* armed */
      assert(service_manager_apply(&m, service_plan(&f, &e).required, 101) == 0);
      assert(fake[SERVICE_LAN].stops == lan_stops + 1 && fake[SERVICE_CLOUD].stops == cloud_stops + 1);
      assert(service_manager_apply(&m, service_plan(&f, &e).required, 102) == 0);
      /* ending 0: commissioning complete (a fabric); 1: the fail-safe expired (none). */
      f.fabric = ending == 0;
      e.fail_safe = false;
      assert(service_manager_apply(&m, service_plan(&f, &e).required, 103) == (LAN | CLD));
      assert(fake[SERVICE_SNTP].starts == 0 && fake[SERVICE_SNTP].stops == 0);
    }
  }
  puts("service manager tests passed");
}
