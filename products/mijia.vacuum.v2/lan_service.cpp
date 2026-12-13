#include "lan_service.h"
#include "ble_policy.h"
#include "boot_health.h"
#include "sdkconfig.h"
#include "wifi_broker_platform.h"
#include "xiaomi_services.h"

#if RVC_BENCH_J1
// A temporary J1 station has no Xiaomi enrollment.
extern "C" void rvc_lan_tick() {}
extern "C" void rvc_lan_poll() {}
extern "C" void rvc_lan_stop() {}
#else
#include "matter_rvc.h"
#include "robot_link.h"
#include "rvc_watchdog.h"
#include "service_manager.h"
#include "xiaomi_enrollment.h"
#include <esp_timer.h>
extern "C" {
#include "time_sntp.h"
}
#if CONFIG_ENABLE_OTA_REQUESTOR
#include "rvc_ota.h"
#else
extern "C" bool boot_health_may_return() { return false; }
#endif

namespace {
bool resetting = false;
#if RVC_XIAOMI_CLOUD
bool start_clock() {
  time_sync_demand(true);
  return true;
}
void stop_clock() { time_sync_demand(false); }
#endif

service_manager_t services = [] {
  service_manager_t m{};
  m.ops[SERVICE_LAN] = {xiaomi_lan_start, xiaomi_lan_stop, xiaomi_lan_serving};
#if RVC_XIAOMI_CLOUD
  m.ops[SERVICE_CLOUD] = {xiaomi_cloud_start, xiaomi_cloud_stop, xiaomi_cloud_running};
  m.ops[SERVICE_SNTP] = {start_clock, stop_clock, time_sync_demanded};
#endif
  return m;
}();

// The boot journal remains the only source of enrollment. No Xiaomi account
// is inferred from a Matter fabric, from an AP or from a station address.
uint32_t required_services(uint32_t now) {
  device_facts_t facts{};
  device_events_t events{};
  facts.wifi_configured = wifi_broker_network_configured();
  facts.fabric = matter_rvc_commissioned();
  events.matter_window = matter_rvc_window_open();
  events.addressed = wifi_broker_station_addressed();
  events.fail_safe = ble_policy_fail_safe();

  XiaomiEnrollment::Snapshot snapshot{};
  if (xiaomi_enrollment().Read(snapshot)) {
    facts.lan_token = snapshot.data.lan_token_present;
#if RVC_XIAOMI_CLOUD
    facts.xiaomi_account =
        snapshot.data.account_uid && snapshot.data.cloud_enabled && xiaomi_cloud_identity_ready();
#endif
  }
  wifi_broker::Wipe(&snapshot, sizeof(snapshot));
#if RVC_XIAOMI_CLOUD
  static bool addressed;
  static uint32_t since;
  if (events.addressed && !addressed)
    since = now;
  addressed = events.addressed;
  events.addressed_s = addressed ? now - since : 0;
  // The RVC must obtain its own network time before Xiaomi Cloud starts.
  // A Matter clock alone must neither start Cloud nor suppress the SNTP request.
  events.sntp_synced = time_sync_sntp_valid();
  events.time_valid = events.sntp_synced;
#else
  (void)now;
#endif
  auto plan = service_plan(&facts, &events);
#if RVC_XIAOMI_CLOUD
  // Avoid overlapping the TLS connection with PASE and signed updates.
  bool busy = ble_policy_commissioning();
#if CONFIG_ENABLE_OTA_REQUESTOR
  busy |= rvc_ota_busy();
#endif
  if (busy)
    plan.required &= ~SERVICE_BIT(SERVICE_CLOUD);
#endif
  return plan.required;
}
} // namespace

extern "C" void rvc_lan_tick() {
  uint32_t now = static_cast<uint32_t>(esp_timer_get_time() / 1000000);
  (void)service_manager_apply(&services, resetting ? 0 : required_services(now), now);
#if RVC_XIAOMI_CLOUD
  static bool was_online;
  bool online = xiaomi_cloud_online();
  if (was_online != online) {
    was_online = online;
    (void)robot_link_set_network(robot_link_network_state(wifi_broker_station_addressed(),
                                                          wifi_broker_network_configured()));
  }
#endif
}

extern "C" void rvc_lan_poll() {
  if (xiaomi_lan_serving()) {
    (void)xiaomi_lan_poll();
#if RVC_XIAOMI_CLOUD
    // A slow LAN batch and the following DNS lookup have independent budgets.
    rvc_watchdog_robot_progress();
#endif
  }
#if RVC_XIAOMI_CLOUD
  if (xiaomi_cloud_running())
    (void)xiaomi_cloud_poll();
#endif
}

extern "C" void rvc_lan_stop() {
  resetting = true;
  (void)service_manager_apply(&services, 0, 0);
}
#endif
