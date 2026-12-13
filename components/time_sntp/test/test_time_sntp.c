#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "time_sntp.h"

/* Every path takes DHCP servers and smoothing from the configuration: off stays off, also on the
 * fallback servers, and the fallback never asks DHCP. */
static void test_plan_respects_configuration(void) {
  for (int bits = 0; bits < 8; ++bits) {
    const time_sync_config_t config = {bits & 1, (bits & 2) != 0, (bits & 4) != 0};
    for (int link = 1; link < 4; ++link) {
      bool ipv4 = link & 1, ipv6 = (link & 2) != 0;
      time_sync_plan_t start = time_sync_plan(&config, ipv4, ipv6, false);
      time_sync_plan_t fallback = time_sync_plan(&config, ipv4, ipv6, true);
      assert(start.dhcp == ((ipv4 && config.dhcp4) || (ipv6 && config.dhcp6)));
      assert(!fallback.dhcp);
      assert(start.smooth == config.smooth && fallback.smooth == config.smooth);
    }
  }
  /* Nothing configured: neither DHCP nor smoothing, whatever the station has. */
  const time_sync_config_t off = {false, false, false};
  time_sync_plan_t plan = time_sync_plan(&off, true, true, false);
  assert(!plan.dhcp && !plan.smooth);
}

#ifndef TIME_SNTP_TEST_CONFIG_OFF

static void test_dhcp_present_uses_dhcp(void) {
  time_sync_test_reset();
  time_sync_test_set_dhcp_available(true, false);
  time_sync_init();
  time_sync_demand(true);
  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_GOT_IP4);

  assert(time_sync_test_is_sntp_running());
  assert(!time_sync_test_is_using_fallback());
  assert(strcmp(time_sync_test_get_server(0), "dhcpv4") == 0);

  // lwIP can move on from a silent DHCP server in the first service window.
  assert(strcmp(time_sync_test_get_server(1), CONFIG_APP_SNTP_FALLBACK_SERVER_1) == 0);
  assert(strcmp(time_sync_test_get_server(2), CONFIG_APP_SNTP_FALLBACK_SERVER_2) == 0);

  time_sync_test_fire_dhcp_timeout();
  assert(!time_sync_test_is_using_fallback());
}

static void test_dhcp_absent_falls_back(void) {
  time_sync_test_reset();
  time_sync_test_set_dhcp_available(false, false);
  time_sync_init();
  time_sync_demand(true);
  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_GOT_IP4);

  assert(time_sync_test_is_sntp_running());
  /* Option 42 would have arrived in the ACK before GOT_IP. */
  assert(time_sync_test_is_using_fallback());

  time_sync_test_fire_dhcp_timeout();
  assert(time_sync_test_is_using_fallback());
  assert(strcmp(time_sync_test_get_server(0), CONFIG_APP_SNTP_FALLBACK_SERVER_1) == 0);
  assert(strcmp(time_sync_test_get_server(1), CONFIG_APP_SNTP_FALLBACK_SERVER_2) == 0);
  assert(strcmp(time_sync_test_get_server(2), CONFIG_APP_SNTP_FALLBACK_SERVER_3) == 0);
}

/* A new ACK may carry no option 42. A previous station's address and a
 * fallback hostname must never win over the current station's lease. */
static void test_new_station_and_retry(void) {
  time_sync_test_reset();
  time_sync_init();
  time_sync_test_set_dhcp_available(true, false);
  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_GOT_IP4);
  assert(!time_sync_test_is_sntp_running());
  time_sync_demand(true);
  assert(strcmp(time_sync_test_get_server(0), "dhcpv4") == 0);

  time_sync_demand(false);
  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_WIFI_DISCONNECTED);
  time_sync_test_set_dhcp_available(false, false);
  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_GOT_IP4);
  time_sync_demand(true);
  assert(strcmp(time_sync_test_get_server(0), CONFIG_APP_SNTP_FALLBACK_SERVER_1) == 0);
  time_sync_demand(false);
  time_sync_demand(true);
  assert(time_sync_test_is_using_fallback());

  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_WIFI_DISCONNECTED);
  time_sync_test_set_dhcp_available(true, false);
  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_GOT_IP4);
  assert(strcmp(time_sync_test_get_server(0), "dhcpv4") == 0);
  assert(!time_sync_test_is_using_fallback());
}

static void test_ipv6_discovery_and_dual_stack(void) {
  time_sync_test_reset();
  time_sync_init();
  time_sync_demand(true);
  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_GOT_IP6);
  assert(!time_sync_test_is_using_fallback());
  time_sync_test_fire_dhcp_timeout();
  assert(time_sync_test_is_using_fallback());

  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_WIFI_DISCONNECTED);
  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_GOT_IP6);
  assert(!time_sync_test_is_using_fallback());
  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_GOT_IP4);
  assert(time_sync_test_is_using_fallback());

  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_WIFI_DISCONNECTED);
  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_GOT_IP6);
  time_sync_test_set_dhcp_available(true, false);
  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_GOT_IP4);
  assert(strcmp(time_sync_test_get_server(0), "dhcpv4") == 0);
  time_sync_test_fire_dhcp_timeout();
  assert(!time_sync_test_is_using_fallback());
  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_LOST_IP);
  assert(time_sync_test_is_sntp_running());
  assert(strcmp(time_sync_test_get_server(0), "dhcpv4") != 0);
  time_sync_test_fire_dhcp_timeout();
  assert(time_sync_test_is_using_fallback());
}

static void test_smooth_mode_on_off(void) {
  time_sync_test_reset();
  time_sync_init();
  assert(time_sync_test_is_smooth_sync());

  time_sync_test_set_smooth_sync(false);
  time_sync_init();
  assert(!time_sync_test_is_smooth_sync());
}

static void test_wait_valid_timeout_and_success(void) {
  time_sync_test_reset();
  time_sync_init();

  assert(!time_sync_wait_valid(1));
  time_sync_test_force_sync();
  assert(time_sync_wait_valid(1));
}

/* SNTP only on demand (docs/SERVICE_LIFECYCLE.md, "Time"). */
static void test_demand(void) {
  time_sync_test_reset();
  time_sync_test_set_dhcp_available(true, true);
  time_sync_init();
  /* An address alone starts nothing. */
  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_GOT_IP4);
  assert(!time_sync_test_is_sntp_running());
  /* Asked with an address: starts at once. Withdrawn: stops. */
  time_sync_demand(true);
  assert(time_sync_test_is_sntp_running());
  time_sync_demand(false);
  assert(!time_sync_test_is_sntp_running() && !time_sync_sntp_valid());
  /* Asked without an address: starts with the address. */
  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_WIFI_DISCONNECTED);
  time_sync_demand(true);
  assert(!time_sync_test_is_sntp_running());
  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_GOT_IP6);
  assert(time_sync_test_is_sntp_running());
  assert(strcmp(time_sync_test_get_server(0), "dhcpv6") == 0);
  /* IPv4 loss while IPv6 stays: still running. */
  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_GOT_IP4);
  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_LOST_IP);
  assert(time_sync_test_is_sntp_running());
  /* The first sync: the manager withdraws its demand and SNTP is not started again, neither
   * by a new demand nor by a new address. */
  time_sync_test_force_sync();
  time_sync_demand(false);
  assert(!time_sync_test_is_sntp_running() && time_sync_sntp_valid());
  time_sync_demand(true);
  assert(!time_sync_test_is_sntp_running());
  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_WIFI_DISCONNECTED);
  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_GOT_IP4);
  assert(!time_sync_test_is_sntp_running());
  /* The clock it set stays valid without a link. */
  assert(time_sync_sntp_valid() && time_sync_is_valid());
  assert(time_sync_test_get_server(-1) == NULL);
  assert(time_sync_test_get_server(CONFIG_SNTP_MAX_SERVERS) == NULL);
}

/* Link loss stops SNTP while it has not synced; a demand still standing restarts it with the
 * next address. */
static void test_link_loss(void) {
  time_sync_test_reset();
  time_sync_test_set_dhcp_available(true, true);
  time_sync_init();
  time_sync_demand(true);
  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_GOT_IP4);
  assert(time_sync_test_is_sntp_running());
  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_LOST_IP);
  assert(!time_sync_test_is_sntp_running() && !time_sync_sntp_valid());
  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_GOT_IP4);
  assert(time_sync_test_is_sntp_running());
  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_WIFI_DISCONNECTED);
  assert(!time_sync_test_is_sntp_running());
}

int main(void) {
  test_plan_respects_configuration();
  test_demand();
  test_link_loss();
  test_dhcp_present_uses_dhcp();
  test_dhcp_absent_falls_back();
  test_new_station_and_retry();
  test_ipv6_discovery_and_dual_stack();
  test_smooth_mode_on_off();
  test_wait_valid_timeout_and_success();

  /* Matter's time and SNTP's are independent; either makes the clock valid. */
  time_sync_test_reset();
  time_sync_init();
  time_sync_set_matter_valid(true);
  assert(time_sync_is_valid() && time_sync_wait_valid(0) && !time_sync_sntp_valid());
  time_sync_test_force_sync();
  time_sync_set_matter_valid(false);
  assert(time_sync_is_valid() && time_sync_sntp_valid());
  time_sync_test_trigger_event(TIME_SYNC_TEST_EVENT_LOST_IP);
  assert(time_sync_is_valid());

  printf("time_sntp tests passed\n");
  return 0;
}
#else
/* Built without CONFIG_APP_SNTP_DHCP4_ENABLE, _DHCP6_ENABLE and _SMOOTH_SYNC: the servers offered
 * by DHCP are not used, on either family, and the clock is stepped, in the first start and after
 * the DHCP wait. */
int main(void) {
  test_plan_respects_configuration();
  for (int event = TIME_SYNC_TEST_EVENT_GOT_IP4; event <= TIME_SYNC_TEST_EVENT_GOT_IP6; ++event) {
    time_sync_test_reset();
    time_sync_test_set_dhcp_available(true, true);
    time_sync_init();
    time_sync_demand(true);
    time_sync_test_trigger_event((time_sync_test_event_t)event);
    assert(time_sync_test_is_sntp_running() && time_sync_test_is_using_fallback());
    assert(strcmp(time_sync_test_get_server(0), CONFIG_APP_SNTP_FALLBACK_SERVER_1) == 0);
    assert(!time_sync_test_is_smooth_sync());
    time_sync_test_fire_dhcp_timeout();
    assert(time_sync_test_is_using_fallback() && !time_sync_test_is_smooth_sync());
  }
  printf("time_sntp tests passed (DHCP and smoothing off)\n");
  return 0;
}
#endif
