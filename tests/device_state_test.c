/* device_state_collect(): the sources put together, a missing one counted as "no". */
#include "device_state.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static bool wifi, fabric, trial, addressed, time_ok, window, readable;
static device_enrollment_t stored;
static bool get_wifi(void) { return wifi; }
static bool get_fabric(void) { return fabric; }
static bool get_trial(void) { return trial; }
static bool get_addressed(void) { return addressed; }
static bool get_time(void) { return time_ok; }
static bool get_window(void) { return window; }
static bool get_enrollment(device_enrollment_t *out) {
  if (!readable)
    return false;
  *out = stored;
  return true;
}
static bool synced, rules, zone;
static uint32_t held_s;
static bool get_synced(void) { return synced; }
static bool get_rules(void) { return rules; }
static bool get_zone(void) { return zone; }
static unsigned held_calls;
static uint32_t get_held(void) {
  held_calls++;
  return held_s;
}
static bool fail_safe;
static bool get_fail_safe(void) { return fail_safe; }
static const device_state_port_t port = {get_wifi,   get_enrollment, get_fabric, get_trial,
                                         get_addressed, get_time,    get_window, get_synced,
                                         get_rules,  get_zone,       get_held,   get_fail_safe};

int main(void) {
  device_facts_t f;
  device_events_t e;
  /* Nothing answers: everything is "no". */
  device_state_collect(NULL, &f, &e);
  assert(!f.wifi_configured && !f.xiaomi_account && !f.lan_token && !f.fabric && !f.trial);
  device_state_port_t empty;
  memset(&empty, 0, sizeof empty);
  device_state_collect(&empty, &f, &e);
  assert(!e.addressed && !e.time_valid && !e.matter_window);

  /* Every source says yes. */
  wifi = fabric = trial = addressed = time_ok = window = readable = true;
  stored = (device_enrollment_t){.account_uid = 1234, .cloud_enabled = true, .lan_token_present = true};
  device_state_collect(&port, &f, &e);
  assert(f.wifi_configured && f.xiaomi_account && f.lan_token && f.fabric && f.trial);
  assert(e.addressed && e.time_valid && e.matter_window);

  /* An account needs a user and the Cloud switch; the token stands alone. */
  stored.cloud_enabled = false;
  device_state_collect(&port, &f, &e);
  assert(!f.xiaomi_account && f.lan_token);
  stored = (device_enrollment_t){.account_uid = 0, .cloud_enabled = true, .lan_token_present = false};
  device_state_collect(&port, &f, &e);
  assert(!f.xiaomi_account && !f.lan_token);

  /* An enrollment that cannot be read yet (paused): no account, no token. */
  stored = (device_enrollment_t){.account_uid = 9, .cloud_enabled = true, .lan_token_present = true};
  readable = false;
  device_state_collect(&port, &f, &e);
  assert(!f.xiaomi_account && !f.lan_token && f.wifi_configured);

  /* Into the plan: a unit with a network and an account, online, runs LAN and Cloud. */
  readable = true;
  fabric = window = trial = false;
  device_state_collect(&port, &f, &e);
  service_plan_t plan = service_plan(&f, &e);
  assert(plan.profile == DEVICE_PROFILE_XIAOMI &&
         plan.required == (SERVICE_BIT(SERVICE_MCU_LINK) | SERVICE_BIT(SERVICE_MATTER) |
                           SERVICE_BIT(SERVICE_LAN) | SERVICE_BIT(SERVICE_CLOUD)));
  /* The SNTP inputs; the address's age counts only while there is an address. */
  synced = rules = zone = true;
  held_s = 75;
  device_state_collect(&port, &f, &e);
  assert(e.sntp_synced && e.rules_active && e.timezone_known && e.addressed_s == 75);
  addressed = false;
  held_calls = 0;
  device_state_collect(&port, &f, &e);
  /* The port is still asked, so it can reset the age while there is no address. */
  assert(e.addressed_s == 0 && held_calls == 1);
  puts("device state tests passed");
}
