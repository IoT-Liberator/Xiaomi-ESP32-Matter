#include "device_state.h"

#include "ble_policy.h"
#include "boot_health.h"
#include "matter_features.h"
#include "matter_lifecycle.h"
extern "C" {
#include "time_sntp.h" // a C header without its own linkage block
}
#include "wifi_broker_platform.h"
#include "xiaomi_enrollment.h"
extern "C" {
#include "xiaomi_services.h"
}

#include <esp_timer.h>

#ifndef CONFIG_APP_SNTP_DHCP_TIMEOUT_MS
#define CONFIG_APP_SNTP_DHCP_TIMEOUT_MS 15000 // components/time_sntp's default
#endif
/* The first SNTP window covers the wait for DHCP-supplied servers and a fallback query. */
static_assert(SERVICE_SNTP_FIRST_S * 1000u >= CONFIG_APP_SNTP_DHCP_TIMEOUT_MS + 10000u,
              "SNTP's first window ends before its fallback servers are asked");
namespace {
bool enrollment(device_enrollment_t *out) {
  XiaomiEnrollment::Snapshot snapshot;
  if (!xiaomi_enrollment().Read(snapshot))
    return false;
  out->account_uid = snapshot.data.account_uid;
  /* The plan's xiaomi_account is exactly what lets the Cloud start (xiaomi_cloud.cpp). */
  out->cloud_enabled = snapshot.data.cloud_enabled && xiaomi_cloud_identity_ready();
  out->lan_token_present = snapshot.data.lan_token_present;
  wifi_broker::Wipe(&snapshot, sizeof(snapshot)); // the token is not needed here
  return true;
}
bool time_valid() { return time_sync_is_valid(); }
bool sntp_synced() { return time_sync_sntp_valid(); }
/* Seconds since the station got the address it holds; asked once a second by the manager. */
uint32_t addressed_s() {
  static int64_t since = -1;
  int64_t now = esp_timer_get_time() / 1000000;
  if (!wifi_broker_station_addressed()) {
    since = -1;
    return 0;
  }
  if (since < 0)
    since = now;
  return static_cast<uint32_t>(now - since);
}

const device_state_port_t port = {
    .wifi_configured = wifi_broker_network_configured,
    .enrollment = enrollment,
    .fabric = matter_lifecycle_commissioned,
    .trial = boot_health_pending,
    .addressed = wifi_broker_station_addressed,
    .time_valid = time_valid,
    .matter_window = matter_lifecycle_window_open,
    .sntp_synced = sntp_synced,
    .rules_active = matter_features_time_rules,
    .timezone_known = matter_features_time_zone,
    .addressed_s = addressed_s,
    .fail_safe = ble_policy_fail_safe,
};
} // namespace

extern "C" const device_state_port_t *device_state_port(void) { return &port; }
