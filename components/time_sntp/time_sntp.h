#pragma once

#include <stdbool.h>
#include <stdint.h>

void time_sync_init(void);
bool time_sync_is_valid(void);
bool time_sync_wait_valid(uint32_t timeout_ms);
void time_sync_resync(void);
bool time_sync_sntp_valid(void);
void time_sync_set_matter_valid(bool valid);
/* SNTP runs only while asked for, with an address and until its first successful sync; a clock
 * it set stays valid (docs/SERVICE_LIFECYCLE.md, "Time"). The service manager asks. */
void time_sync_demand(bool wanted);
bool time_sync_demanded(void);

/* The configuration (Kconfig APP_SNTP_*): servers from DHCPv4, from DHCPv6, smooth adjustment. */
typedef struct {
  bool dhcp4;
  bool dhcp6;
  bool smooth;
} time_sync_config_t;
/* How SNTP is started. */
typedef struct {
  bool dhcp;   /* take servers from DHCP */
  bool smooth; /* adjust the clock smoothly instead of stepping it */
} time_sync_plan_t;
/* Pure. DHCP-provided servers only for an address family the station has and the configuration
 * allows, never on the fallback servers (`fallback`); smoothing only when configured, in every
 * path. */
time_sync_plan_t time_sync_plan(const time_sync_config_t *config, bool ipv4, bool ipv6,
                                bool fallback);

#ifdef MIOT_HOST_TEST

typedef enum {
  TIME_SYNC_TEST_EVENT_GOT_IP4 = 0,
  TIME_SYNC_TEST_EVENT_GOT_IP6,
  TIME_SYNC_TEST_EVENT_LOST_IP, /* IPv4 address loss */
  TIME_SYNC_TEST_EVENT_WIFI_DISCONNECTED,
} time_sync_test_event_t;

void time_sync_test_reset(void);
void time_sync_test_set_dhcp_available(bool dhcp_v4, bool dhcp_v6);
void time_sync_test_set_smooth_sync(bool enabled);
void time_sync_test_trigger_event(time_sync_test_event_t event);
void time_sync_test_fire_dhcp_timeout(void);
void time_sync_test_force_sync(void);
bool time_sync_test_is_sntp_running(void);
bool time_sync_test_is_using_fallback(void);
bool time_sync_test_is_smooth_sync(void);
const char *time_sync_test_get_server(int index);

#endif
