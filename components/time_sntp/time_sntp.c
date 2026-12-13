#include "time_sntp.h"
#ifndef MIOT_HOST_TEST
#include "lwip/opt.h"
#include "sdkconfig.h"
#endif

#include <string.h>

#ifndef CONFIG_APP_SNTP_DHCP_TIMEOUT_MS
#define CONFIG_APP_SNTP_DHCP_TIMEOUT_MS 15000
#endif

/* A Kconfig bool that is off is absent from sdkconfig.h: absent means off, never a default of
 * on. */
#if defined(CONFIG_APP_SNTP_DHCP4_ENABLE) && CONFIG_APP_SNTP_DHCP4_ENABLE
#define SNTP_DHCP4 true
#else
#define SNTP_DHCP4 false
#endif
#if defined(CONFIG_APP_SNTP_DHCP6_ENABLE) && CONFIG_APP_SNTP_DHCP6_ENABLE
#define SNTP_DHCP6 true
#else
#define SNTP_DHCP6 false
#endif
#if defined(CONFIG_APP_SNTP_SMOOTH_SYNC) && CONFIG_APP_SNTP_SMOOTH_SYNC
#define SNTP_SMOOTH true
#else
#define SNTP_SMOOTH false
#endif

#ifndef CONFIG_APP_SNTP_FALLBACK_SERVER_1
#define CONFIG_APP_SNTP_FALLBACK_SERVER_1 ""
#endif

#ifndef CONFIG_APP_SNTP_FALLBACK_SERVER_2
#define CONFIG_APP_SNTP_FALLBACK_SERVER_2 ""
#endif

#ifndef CONFIG_APP_SNTP_FALLBACK_SERVER_3
#define CONFIG_APP_SNTP_FALLBACK_SERVER_3 ""
#endif

#ifndef CONFIG_SNTP_MAX_SERVERS
#ifdef CONFIG_LWIP_SNTP_MAX_SERVERS
#define CONFIG_SNTP_MAX_SERVERS CONFIG_LWIP_SNTP_MAX_SERVERS
#else
#define CONFIG_SNTP_MAX_SERVERS 3
#endif
#endif

static const time_sync_config_t g_config = {SNTP_DHCP4, SNTP_DHCP6, SNTP_SMOOTH};

time_sync_plan_t time_sync_plan(const time_sync_config_t *config, bool ipv4, bool ipv6,
                                bool fallback) {
  time_sync_plan_t plan;
  plan.dhcp = !fallback && ((ipv4 && config->dhcp4) || (ipv6 && config->dhcp6));
  plan.smooth = config->smooth;
  return plan;
}

/* Shared by the host harness and the ESP-IDF event adapter. LOST_IP is IPv4-only;
 * Wi-Fi disconnection invalidates both families, including IPv6-only stations. */
typedef enum { LINK_GOT_V4, LINK_GOT_V6, LINK_LOST_V4, LINK_DISCONNECTED } link_event_t;
static struct {
  bool ipv4;
  bool ipv6;
} g_link;

static void time_sync_maybe_start(void);
static void time_sync_stop(void);
static void time_sync_clear_servers(void);
static bool time_sync_dhcp_slot(int index, bool ipv4);
static void time_sync_set_name(int index, const char *name);

// DHCP writes a contiguous prefix of numeric addresses, clearing the rest.
// Keep it first and fill the available slots so lwIP can try another server
// after its receive timeout without restarting the client.
static int time_sync_dhcp_count(void) {
  int count = 0;
  while (count < CONFIG_SNTP_MAX_SERVERS &&
         (time_sync_dhcp_slot(count, true) || time_sync_dhcp_slot(count, false)))
    ++count;
  return count;
}

static void time_sync_fill_fallbacks(int first) {
  static const char *const names[] = {CONFIG_APP_SNTP_FALLBACK_SERVER_1,
                                      CONFIG_APP_SNTP_FALLBACK_SERVER_2,
                                      CONFIG_APP_SNTP_FALLBACK_SERVER_3};
  for (int i = 0; i < 3 && first < CONFIG_SNTP_MAX_SERVERS; ++i) {
    if (*names[i])
      time_sync_set_name(first++, names[i]);
  }
}

/* lwIP handles DHCPv4 option 42 in the ACK, before GOT_IP. Only stateless
 * DHCPv6 can deliver a new server after the first address event. */
#if defined(MIOT_HOST_TEST) || (LWIP_IPV6_DHCP6 && LWIP_DHCP6_GET_NTP_SRV)
#define HAVE_SNTP_DHCP6 true
#else
#define HAVE_SNTP_DHCP6 false
#endif
static bool time_sync_wait_for_dhcp6(void) {
  return HAVE_SNTP_DHCP6 && g_config.dhcp6 && g_link.ipv6 && !g_link.ipv4;
}

/* SNTP is the clock's last resort (docs/SERVICE_LIFECYCLE.md, "Time"): it runs only while a
 * consumer asks for it (time_sync_demand()), the station has an address and no sync has
 * succeeded yet. A clock once set stays valid when the link goes: it keeps running. */
static volatile bool g_demand;

static bool time_sync_connected(void) { return g_link.ipv4 || g_link.ipv6; }

static void time_sync_link_event(link_event_t event) {
  switch (event) {
  case LINK_GOT_V4:
    if (!g_link.ipv4 && g_link.ipv6)
      time_sync_stop(); // Re-evaluate the DHCPv4 ACK immediately on a dual-stack link.
    g_link.ipv4 = true;
    break;
  case LINK_GOT_V6:
    g_link.ipv6 = true;
    break;
  case LINK_LOST_V4:
    if (g_link.ipv4 && g_link.ipv6 && time_sync_dhcp_slot(0, true)) {
      // DHCP supplies a single family at a time. Discard its IPv4 lease
      // before continuing on the remaining IPv6 link.
      time_sync_stop();
      time_sync_clear_servers();
    }
    g_link.ipv4 = false;
    break;
  case LINK_DISCONNECTED:
    g_link.ipv4 = false;
    g_link.ipv6 = false;
    break;
  }
  if (!time_sync_connected()) {
    time_sync_stop();
    // An ACK without option 42 leaves the previous server table untouched.
    time_sync_clear_servers();
  } else if (g_demand) {
    time_sync_maybe_start();
  }
}

bool time_sync_demanded(void) { return g_demand; }
void time_sync_demand(bool wanted) {
  g_demand = wanted;
  if (wanted)
    time_sync_maybe_start();
  else
    time_sync_stop();
}

#ifdef MIOT_HOST_TEST

typedef struct {
  bool dhcp_v4_available;
  bool dhcp_v6_available;
  bool smooth_sync_enabled;
  bool smooth_sync_override;
  bool time_valid;
  bool matter_valid;
  bool sntp_running;
  bool using_fallback;
  char servers[CONFIG_SNTP_MAX_SERVERS][64];
} time_sntp_state_t;

static time_sntp_state_t g_state;

static void time_sync_set_valid(bool valid) { g_state.time_valid = valid; }

static bool time_sync_dhcp_slot(int index, bool ipv4) {
  return index == 0 && (ipv4 ? (g_link.ipv4 && g_config.dhcp4 && g_state.dhcp_v4_available)
                             : (g_link.ipv6 && g_config.dhcp6 && g_state.dhcp_v6_available));
}

static void time_sync_set_name(int index, const char *name) {
  strncpy(g_state.servers[index], name, sizeof(g_state.servers[index]) - 1u);
  g_state.servers[index][sizeof(g_state.servers[index]) - 1u] = '\0';
}

static void time_sync_clear_servers(void) {
  for (int i = 0; i < CONFIG_SNTP_MAX_SERVERS; i++) {
    g_state.servers[i][0] = '\0';
  }
}

static void time_sync_start_sntp(bool timeout) {
  g_state.sntp_running = true;
  time_sync_clear_servers();
  int count = time_sync_dhcp_count();
  if (count)
    time_sync_set_name(0, time_sync_dhcp_slot(0, true) ? "dhcpv4" : "dhcpv6");
  g_state.using_fallback = !count && (timeout || !time_sync_wait_for_dhcp6());
  if (count || g_state.using_fallback)
    time_sync_fill_fallbacks(count);
}

static void time_sync_maybe_start(void) {
  if (!time_sync_connected() || g_state.sntp_running || g_state.time_valid) {
    return;
  }
  time_sync_plan_t plan = time_sync_plan(&g_config, g_link.ipv4, g_link.ipv6, false);
  if (!g_state.smooth_sync_override)
    g_state.smooth_sync_enabled = plan.smooth;
  time_sync_start_sntp(false);
}

void time_sync_init(void) {
  if (!g_state.smooth_sync_override) {
    g_state.smooth_sync_enabled = g_config.smooth;
  }
  memset(&g_link, 0, sizeof(g_link));
  g_demand = false;
  g_state.time_valid = false;
  g_state.sntp_running = false;
  g_state.using_fallback = false;
  time_sync_clear_servers();
}

bool time_sync_is_valid(void) { return g_state.time_valid || g_state.matter_valid; }

bool time_sync_wait_valid(uint32_t timeout_ms) {
  (void)timeout_ms;
  return g_state.time_valid || g_state.matter_valid;
}

bool time_sync_sntp_valid(void) { return g_state.time_valid; }
void time_sync_set_matter_valid(bool valid) { g_state.matter_valid = valid; }

void time_sync_resync(void) {
  if (!time_sync_connected()) {
    return;
  }
  g_state.sntp_running = false;
  time_sync_set_valid(false);
  time_sync_maybe_start();
}

void time_sync_test_reset(void) {
  memset(&g_link, 0, sizeof(g_link));
  g_demand = false;
  memset(&g_state, 0, sizeof(g_state));
  g_state.smooth_sync_enabled = g_config.smooth;
}

void time_sync_test_set_dhcp_available(bool dhcp_v4, bool dhcp_v6) {
  g_state.dhcp_v4_available = dhcp_v4;
  g_state.dhcp_v6_available = dhcp_v6;
}

void time_sync_test_set_smooth_sync(bool enabled) {
  g_state.smooth_sync_enabled = enabled;
  g_state.smooth_sync_override = true;
}

static void time_sync_stop(void) {
  g_state.sntp_running = false;
  g_state.using_fallback = false;
  time_sync_clear_servers();
}

void time_sync_test_trigger_event(time_sync_test_event_t event) {
  switch (event) {
  case TIME_SYNC_TEST_EVENT_GOT_IP4:
    time_sync_link_event(LINK_GOT_V4);
    break;
  case TIME_SYNC_TEST_EVENT_GOT_IP6:
    time_sync_link_event(LINK_GOT_V6);
    break;
  case TIME_SYNC_TEST_EVENT_LOST_IP:
    time_sync_link_event(LINK_LOST_V4);
    break;
  case TIME_SYNC_TEST_EVENT_WIFI_DISCONNECTED:
    time_sync_link_event(LINK_DISCONNECTED);
    break;
  }
}

void time_sync_test_fire_dhcp_timeout(void) {
  if (g_state.sntp_running && time_sync_wait_for_dhcp6())
    time_sync_start_sntp(true);
}

void time_sync_test_force_sync(void) { time_sync_set_valid(true); }

bool time_sync_test_is_sntp_running(void) { return g_state.sntp_running; }

bool time_sync_test_is_using_fallback(void) { return g_state.using_fallback; }

bool time_sync_test_is_smooth_sync(void) { return g_state.smooth_sync_enabled; }

const char *time_sync_test_get_server(int index) {
  if (index < 0 || index >= CONFIG_SNTP_MAX_SERVERS) {
    return NULL;
  }
  return g_state.servers[index];
}

#else

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "lwip/ip_addr.h"

static const char *TAG = "time_sntp";

static EventGroupHandle_t g_time_event;
static esp_timer_handle_t g_dhcp_timer;

static bool g_sntp_running;

#define TIME_SYNC_VALID_BIT BIT0
#define TIME_MATTER_VALID_BIT BIT1

static void time_sync_notification_cb(struct timeval *tv);

static void time_sync_set_valid(bool valid) {
  if (g_time_event == NULL) {
    return;
  }
  if (valid) {
    (void)xEventGroupSetBits(g_time_event, TIME_SYNC_VALID_BIT);
  } else {
    (void)xEventGroupClearBits(g_time_event, TIME_SYNC_VALID_BIT);
  }
}

static void time_sync_clear_servers(void) {
  // setservername(i, NULL) alone leaves the previous DNS result in addr.
  for (int i = 0; i < CONFIG_SNTP_MAX_SERVERS; ++i)
    esp_sntp_setserver(i, NULL);
}

static bool time_sync_dhcp_slot(int index, bool ipv4) {
  if (ipv4 ? (!g_link.ipv4 || !g_config.dhcp4) : (!g_link.ipv6 || !g_config.dhcp6))
    return false;
  // A DNS resolution leaves the hostname beside the numeric address.
  // DHCP clears the name when it supplies an address.
  if (esp_sntp_getservername(index))
    return false;
  const ip_addr_t *addr = esp_sntp_getserver(index);
  return addr && !ip_addr_isany(addr) && (bool)IP_IS_V4(addr) == ipv4;
}

static void time_sync_set_name(int index, const char *name) {
  esp_sntp_setserver(index, NULL);
  esp_sntp_setservername(index, name);
}

static void time_sync_start_sntp(bool timeout);

static void time_sync_dhcp_timeout(void *arg) {
  (void)arg;
  if (!g_sntp_running || !time_sync_wait_for_dhcp6())
    return;
  int count = time_sync_dhcp_count();
  if (count)
    time_sync_fill_fallbacks(count);
  else
    time_sync_start_sntp(true);
}

static void time_sync_start_dhcp_timer(void) {
  if (g_dhcp_timer == NULL) {
    return;
  }
  (void)esp_timer_stop(g_dhcp_timer);
  (void)esp_timer_start_once(g_dhcp_timer, CONFIG_APP_SNTP_DHCP_TIMEOUT_MS * 1000ULL);
}

static void time_sync_stop_dhcp_timer(void) {
  if (g_dhcp_timer == NULL) {
    return;
  }
  (void)esp_timer_stop(g_dhcp_timer);
}

static void time_sync_notification_cb(struct timeval *tv) {
  (void)tv;
  ESP_LOGI(TAG, "SNTP time sync complete");
  time_sync_set_valid(true);
}

static void time_sync_start_sntp(bool timeout) {
  if (g_sntp_running && !timeout)
    return;
  int count = time_sync_dhcp_count();
  bool wait = !count && !timeout && time_sync_wait_for_dhcp6();
  ESP_LOGI(TAG, "%s", count || wait ? "Starting SNTP with DHCP" : "Applying fallback SNTP servers");
  esp_sntp_stop();
  esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
  if (!count)
    time_sync_clear_servers();
  if (!wait)
    time_sync_fill_fallbacks(count);
  esp_sntp_set_sync_mode(g_config.smooth ? SNTP_SYNC_MODE_SMOOTH : SNTP_SYNC_MODE_IMMED);
  esp_sntp_set_time_sync_notification_cb(time_sync_notification_cb);
  esp_sntp_init();
  g_sntp_running = true;
  if (wait)
    time_sync_start_dhcp_timer();
}

static void time_sync_maybe_start(void) {
  if (!time_sync_connected() || time_sync_sntp_valid()) {
    return;
  }
  time_sync_start_sntp(false);
}

static void time_sync_stop(void) {
  if (!g_sntp_running)
    return;
  ESP_LOGI(TAG, "Stopping SNTP");
  g_sntp_running = false;
  time_sync_stop_dhcp_timer();
  esp_sntp_stop();
}

static void time_sync_ip_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id,
                                       void *event_data) {
  (void)arg;
  if (event_base == WIFI_EVENT) {
    if (event_id == WIFI_EVENT_STA_DISCONNECTED)
      time_sync_link_event(LINK_DISCONNECTED);
    return;
  }
  switch (event_id) {
  case IP_EVENT_STA_GOT_IP:
    ESP_LOGI(TAG, "IPv4 acquired");
    time_sync_link_event(LINK_GOT_V4);
    break;
  case IP_EVENT_GOT_IP6: {
    /* GOT_IP6 also covers other interfaces. Matter owns WIFI_STA_DEF. */
    const ip_event_got_ip6_t *event = event_data;
    esp_netif_t *station = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (event && station && event->esp_netif == station) {
      ESP_LOGI(TAG, "Station IPv6 acquired");
      time_sync_link_event(LINK_GOT_V6);
    }
    break;
  }
  case IP_EVENT_STA_LOST_IP:
    time_sync_link_event(LINK_LOST_V4);
    break;
  default:
    break;
  }
}

void time_sync_init(void) {
#if LWIP_DHCP_GET_NTP_SRV
  // app_main has brought up TCP/IP but not Wi-Fi. Accept ACKs even when
  // SNTP is idle, including on the next station after a fallback.
  esp_sntp_servermode_dhcp(g_config.dhcp4 || (g_config.dhcp6 && HAVE_SNTP_DHCP6));
#endif
  if (g_time_event == NULL) {
    g_time_event = xEventGroupCreate();
  }

  if (g_dhcp_timer == NULL) {
    const esp_timer_create_args_t args = {
        .callback = time_sync_dhcp_timeout,
        .arg = NULL,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "sntp_dhcp",
    };
    ESP_ERROR_CHECK(esp_timer_create(&args, &g_dhcp_timer));
  }

  memset(&g_link, 0, sizeof(g_link));
  g_sntp_running = false;
  g_demand = false;

  time_sync_set_valid(false);

  ESP_ERROR_CHECK(
      esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &time_sync_ip_event_handler, NULL));
  ESP_ERROR_CHECK(
      esp_event_handler_register(IP_EVENT, IP_EVENT_GOT_IP6, &time_sync_ip_event_handler, NULL));
  ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_LOST_IP,
                                             &time_sync_ip_event_handler, NULL));
  ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED,
                                             &time_sync_ip_event_handler, NULL));
}

bool time_sync_is_valid(void) {
  return g_time_event &&
         (xEventGroupGetBits(g_time_event) & (TIME_SYNC_VALID_BIT | TIME_MATTER_VALID_BIT));
}

bool time_sync_wait_valid(uint32_t timeout_ms) {
  if (g_time_event == NULL) {
    return g_time_event &&
           (xEventGroupGetBits(g_time_event) & (TIME_SYNC_VALID_BIT | TIME_MATTER_VALID_BIT));
  }
  EventBits_t bits = xEventGroupWaitBits(g_time_event, TIME_SYNC_VALID_BIT | TIME_MATTER_VALID_BIT,
                                         pdFALSE, pdFALSE, pdMS_TO_TICKS(timeout_ms));
  return (bits & (TIME_SYNC_VALID_BIT | TIME_MATTER_VALID_BIT)) != 0;
}

bool time_sync_sntp_valid(void) {
  return g_time_event && (xEventGroupGetBits(g_time_event) & TIME_SYNC_VALID_BIT);
}
void time_sync_set_matter_valid(bool valid) {
  if (!g_time_event)
    return;
  if (valid)
    xEventGroupSetBits(g_time_event, TIME_MATTER_VALID_BIT);
  else
    xEventGroupClearBits(g_time_event, TIME_MATTER_VALID_BIT);
}

void time_sync_resync(void) {
  if (!time_sync_connected()) {
    return;
  }
  ESP_LOGI(TAG, "Forcing SNTP resync");
  time_sync_set_valid(false);
  g_sntp_running = false;
  time_sync_maybe_start();
}

#endif
