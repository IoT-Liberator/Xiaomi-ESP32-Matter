#include "device_state.h"
#include "service_manager.h"
#include "service_report.h"
#include "time_sntp.h"
#include "xiaomi_services.h"

#include "esp_timer.h"

/* SNTP as a service: asked for, or not (components/time_sntp). */
static bool sntp_start(void) {
  time_sync_demand(true);
  return true;
}
static void sntp_stop(void) { time_sync_demand(false); }

static service_manager_t manager = {
    .ops =
        {
            [SERVICE_LAN] = {xiaomi_lan_start, xiaomi_lan_stop, xiaomi_lan_serving},
            [SERVICE_CLOUD] = {xiaomi_cloud_start, xiaomi_cloud_stop, xiaomi_cloud_running},
            [SERVICE_SNTP] = {sntp_start, sntp_stop, time_sync_demanded},
        },
};

void service_manager_tick(void) {
  device_facts_t facts;
  device_events_t events;
  device_state_collect(device_state_port(), &facts, &events);
  service_plan_t plan = service_plan(&facts, &events);
  uint32_t running =
      service_manager_apply(&manager, plan.required, (uint32_t)(esp_timer_get_time() / 1000000));
  service_plan_report(&facts, &events, &plan, running);
  service_stacks_report();
}
