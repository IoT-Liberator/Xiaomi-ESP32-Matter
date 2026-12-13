#include "service_report.h"
#include "heap_trace_hooks.h"

#include "esp_heap_caps.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include <stdio.h>
#include <string.h>

/* Printed only by a diagnostic build (CONFIG_SERVICE_PLAN_LOG); a release image keeps none of it.
 * One line at the first call and one on every change, with the free heap at that moment, so that
 * a log shows what each state runs and what memory it had. The managed services only (LAN, Cloud,
 * SNTP) are listed as running. */
void service_plan_report(const device_facts_t *facts, const device_events_t *events,
                         const service_plan_t *plan, uint32_t running) {
#if CONFIG_SERVICE_PLAN_LOG
  static bool reported;
  static device_facts_t last_facts;
  static service_plan_t last_plan;
  static uint32_t last_running;
  char required[48], up[48];
  if (reported && !memcmp(facts, &last_facts, sizeof *facts) &&
      plan->profile == last_plan.profile && plan->required == last_plan.required &&
      running == last_running)
    return;
  reported = true;
  last_facts = *facts;
  last_plan = *plan;
  last_running = running;
  service_plan_names(plan->required, required, sizeof required);
  service_plan_names(running, up, sizeof up);
  esp_rom_printf("service_plan: profile %s%s: required %s, running %s (address %d, time %d, "
                 "window %d, rules %d, zone %d); heap free %u, largest %u, minimum %u\n",
                 device_profile_name(plan->profile), facts->trial ? " (trial)" : "", required, up,
                 events->addressed, events->time_valid, events->matter_window, events->rules_active,
                 events->timezone_known, (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT));
#else
  (void)facts, (void)events, (void)plan, (void)running;
#endif
}

#if CONFIG_SERVICE_PLAN_LOG
/* The least stack each task has had free, in bytes, every 30 s: what a stack size can be cut to
 * (docs/SERVICE_LIFECYCLE.md, step 4). -1: no such task. */
static void stacks(void) {
  static const char *const names[] = {"main", "mcu_port",  "xiaomi",  "CHIP",       "tcpip",
                                      "wifi", "esp_timer", "sys_evt", "mcu_update", "miio_ota"};
  char line[320];
  size_t used = 0;
  for (size_t i = 0; i < sizeof names / sizeof names[0] && used < sizeof line; ++i) {
    TaskHandle_t task = xTaskGetHandle(names[i]);
    int n = snprintf(line + used, sizeof line - used, " %s=%d", names[i],
                     task ? (int)uxTaskGetStackHighWaterMark(task) : -1);
    if (n < 0)
      break;
    used += (size_t)n;
  }
  esp_rom_printf("service_stacks:%s\n", line);
}
#endif

void service_stacks_report(void) {
#if CONFIG_SERVICE_PLAN_LOG
  static int64_t next;
  int64_t now = esp_timer_get_time();
  if (now < next)
    return;
  next = now + 30000000;
  stacks();
  service_heap_watch_start();
#endif
}

#if CONFIG_SERVICE_PLAN_LOG
static size_t tls_free = SIZE_MAX, tls_largest = SIZE_MAX;
static unsigned tls_steps;
#endif

void service_tls_sample(void) {
#if CONFIG_SERVICE_PLAN_LOG
  size_t free_now = heap_caps_get_free_size(MALLOC_CAP_8BIT);
  size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
  if (free_now < tls_free)
    tls_free = free_now;
  if (largest < tls_largest)
    tls_largest = largest;
  ++tls_steps;
#endif
}

void service_tls_report(int outcome) {
#if CONFIG_SERVICE_PLAN_LOG
  if (!tls_steps)
    return;
  /* The least between steps; the peak inside a step shows only in the minimum since start. */
  esp_rom_printf("service_tls: outcome %d, %u samples; least free %u, least largest block %u; "
                 "minimum since start %u\n",
                 outcome, tls_steps, (unsigned)tls_free, (unsigned)tls_largest,
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT));
  tls_free = tls_largest = SIZE_MAX;
  tls_steps = 0;
#else
  (void)outcome;
#endif
}

#if CONFIG_SERVICE_PLAN_LOG
/* Every 10 ms from the first stacks report on (the runtime's start): the least free heap and
 * largest free block of the current window, and a line at each new low of the largest block (512
 * bytes or more below the last one printed), so that it stands next to the SDK's own CASE lines in
 * a full log. Sampled on the esp_timer task: a peak shorter than 10 ms can be missed, the minimum
 * since start cannot. */
static esp_timer_handle_t watch_timer;
static volatile size_t watch_free = SIZE_MAX, watch_largest = SIZE_MAX;
static size_t watch_printed = SIZE_MAX;
static volatile unsigned watch_samples;

static void watch_sample(void *arg) {
  (void)arg;
  size_t free_now = heap_caps_get_free_size(MALLOC_CAP_8BIT);
  size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
  if (free_now < watch_free)
    watch_free = free_now;
  if (largest < watch_largest)
    watch_largest = largest;
  ++watch_samples;
  if (largest + 512 <= watch_printed) {
    watch_printed = largest;
    esp_rom_printf("service_heap: new low, largest block %u, free %u\n", (unsigned)largest,
                   (unsigned)free_now);
    heap_holders_print("new low");
  }
}
#endif

void service_heap_watch_start(void) {
#if CONFIG_SERVICE_PLAN_LOG
  if (watch_timer)
    return;
  const esp_timer_create_args_t args = {.callback = watch_sample, .name = "heap_watch"};
  if (esp_timer_create(&args, &watch_timer) == ESP_OK &&
      esp_timer_start_periodic(watch_timer, 10000) != ESP_OK) {
    esp_timer_delete(watch_timer);
    watch_timer = NULL;
  }
#endif
}

void service_commissioning_report(int phase) {
#if CONFIG_SERVICE_PLAN_LOG
  static const char *const names[] = {"secure session established", "complete",
                                      "fail-safe expired"};
  service_heap_watch_start();
  esp_rom_printf("service_commissioning: %s; since the last line %u samples, least free %u, "
                 "least largest block %u; minimum since start %u\n",
                 phase >= 0 && phase < 3 ? names[phase] : "?", watch_samples, (unsigned)watch_free,
                 (unsigned)watch_largest,
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT));
  watch_free = watch_largest = SIZE_MAX;
  watch_samples = 0;
#else
  (void)phase;
#endif
}
