#include "service_plan.h"

#include <string.h>

service_ble_boot_t service_ble_boot(bool wifi_configured, bool fabric) {
  if (!wifi_configured)
    return SERVICE_BLE_ON;
  return fabric ? SERVICE_BLE_OFF : SERVICE_BLE_WINDOW;
}

service_ble_step_t service_ble_stop(service_ble_boot_t boot, bool fabric, bool window_open,
                                    bool connected, bool fail_safe, int32_t quiet_ms) {
  if (boot != SERVICE_BLE_WINDOW || !fabric || window_open || connected || fail_safe)
    return SERVICE_BLE_KEEP;
  if (quiet_ms < 0)
    return SERVICE_BLE_QUIET;
  return (uint32_t)quiet_ms >= SERVICE_BLE_QUIET_MS ? SERVICE_BLE_SHUTDOWN : SERVICE_BLE_WAIT;
}

device_profile_t device_profile(const device_facts_t *facts) {
  if (!facts->wifi_configured)
    return DEVICE_PROFILE_CONFIGURATION;
  if (facts->fabric)
    return facts->xiaomi_account ? DEVICE_PROFILE_BOTH : DEVICE_PROFILE_MATTER;
  return facts->xiaomi_account ? DEVICE_PROFILE_XIAOMI : DEVICE_PROFILE_NETWORK;
}

service_plan_t service_plan(const device_facts_t *facts, const device_events_t *events) {
  service_plan_t plan = {device_profile(facts), 0, 0};
  bool online = facts->wifi_configured && events->addressed;
  /* The MCU and Matter run in every profile: Matter is how a unit without a fabric gets one. */
  plan.required = SERVICE_BIT(SERVICE_MCU_LINK) | SERVICE_BIT(SERVICE_MATTER);
  /* Bluetooth LE sets up a network on a unit without one, and is Matter's way in on a unit with
   * a network and no fabric while a commissioning window is open (owner's decision of
   * 2026-12-09). A unit with a fabric never starts it and gives its memory to the heap; going
   * back is a restart. */
  if (plan.profile == DEVICE_PROFILE_CONFIGURATION || (!facts->fabric && events->matter_window))
    plan.required |= SERVICE_BIT(SERVICE_BLE);
  /* Time (owner's decision of 2026-12-09): once addressed, SNTP runs first, for at most
   * SERVICE_SNTP_FIRST_S seconds, with nothing but Matter beside it; a clock already set (by
   * the Matter controller, the Cloud, an earlier sync) skips it. Only for a consumer: the Cloud,
   * whose login checks certificates by the time (xiaomi_account is the Cloud's own start
   * precondition), and active rules with a time zone on a unit with a fabric or an account. A
   * consumer still without time tries again in a window of the same length every
   * SERVICE_SNTP_RETRY_S seconds; the LAN service, already running, is not stopped for it. */
  bool cloud_waits = facts->xiaomi_account && facts->lan_token;
  bool rules_wait =
      (facts->fabric || facts->xiaomi_account) && events->rules_active && events->timezone_known;
  bool sntp_wanted =
      online && !events->time_valid && !events->sntp_synced && (cloud_waits || rules_wait);
  bool first = sntp_wanted && events->addressed_s < SERVICE_SNTP_FIRST_S;
  if (first || (sntp_wanted && events->addressed_s % SERVICE_SNTP_RETRY_S < SERVICE_SNTP_FIRST_S))
    plan.required |= SERVICE_BIT(SERVICE_SNTP);
  /* MIIO on the LAN answers the holder of the token, once there is an address to answer on and
   * the first SNTP window is over. */
  /* While a commissioning fail-safe is armed, and only then (owner's decision of 2026-12-09), the
   * LAN service and the Cloud give their memory to the commissioner; they start again when it is
   * disarmed, by success or by expiry: on the Dormitor bench (2026-12-09) the CASE Sigma2 after
   * AddNOC found no packet buffer, with LAN running and the largest free block at 1,472 bytes. */
  if (online && facts->lan_token && !first && !events->fail_safe)
    plan.required |= SERVICE_BIT(SERVICE_LAN);
  /* The Cloud needs an account, an address and a valid time (TLS checks certificates by it). */
  if (online && facts->xiaomi_account && facts->lan_token && events->time_valid &&
      !events->fail_safe)
    plan.required |= SERVICE_BIT(SERVICE_CLOUD);
  return plan;
}

const char *device_profile_name(device_profile_t profile) {
  switch (profile) {
  case DEVICE_PROFILE_CONFIGURATION:
    return "configuration";
  case DEVICE_PROFILE_NETWORK:
    return "network";
  case DEVICE_PROFILE_XIAOMI:
    return "xiaomi";
  case DEVICE_PROFILE_MATTER:
    return "matter";
  case DEVICE_PROFILE_BOTH:
    return "matter+xiaomi";
  }
  return "?";
}

const char *service_name(service_id_t id) {
  static const char *const names[SERVICE_COUNT] = {"mcu_link", "matter", "ble",
                                                   "lan",      "cloud",  "sntp"};
  return (unsigned)id < SERVICE_COUNT ? names[id] : "?";
}

void service_plan_names(uint32_t services, char *out, size_t size) {
  size_t used = 0;
  if (!size)
    return;
  out[0] = 0;
  for (unsigned id = 0; id < SERVICE_COUNT; ++id) {
    const char *name = service_name((service_id_t)id);
    size_t length = strlen(name) + (used ? 1 : 0);
    if (!(services & SERVICE_BIT(id)))
      continue;
    if (used + length + 1 > size)
      break;
    if (used)
      out[used++] = ',';
    memcpy(out + used, name, strlen(name) + 1);
    used += strlen(name);
  }
  if (!used && size > 1) {
    out[0] = '-';
    out[1] = 0;
  }
}
