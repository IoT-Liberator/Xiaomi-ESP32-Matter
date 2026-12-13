#include "rvc_watchdog.h"
#include <stdbool.h>
#include <stddef.h>

#ifndef MIOT_HOST_TEST
#include "esp_attr.h"
#include "esp_err.h"
#include "esp_freertos_hooks.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "sdkconfig.h"
#endif

enum { FAST_US = CONFIG_ESP_TASK_WDT_TIMEOUT_S * 1000000u, SLOW_US = 60000000u };
#define REPORT_MAGIC 0x57445431u

// One receipt, committed last, consumed on the very next boot. Never persist
// normal heartbeats. Keep every access aligned and 32-bit, including in IRAM.
RTC_NOINIT_ATTR static volatile struct {
  uint32_t magic, tasks, age_us, limit_us, check;
} rtc;
static rvc_watchdog_report_t last;

static void IRAM_ATTR record(uint32_t tasks, uint32_t age, uint32_t limit) {
  rtc.magic = 0;
  rtc.tasks = tasks;
  rtc.age_us = age;
  rtc.limit_us = limit;
  rtc.check = REPORT_MAGIC ^ tasks ^ age ^ limit;
  rtc.magic = REPORT_MAGIC;
}

rvc_watchdog_report_t rvc_watchdog_last(void) { return last; }

// Single-core ESP32. IDF feeds the hardware TWDT only after all subscribers
// report. Keep independent timestamps for attribution, without parsing SDK log
// strings or calling the flash-resident TWDT query API in its interrupt.
static volatile uint32_t uart_at, idle_at;
static volatile bool uart_seen, idle_seen;

static bool IRAM_ATTR idle_progress(void) {
  idle_at = (uint32_t)esp_timer_get_time();
  idle_seen = true;
  return true; // Allow sleep.
}

void rvc_watchdog_uart_progress(void) {
  uart_at = (uint32_t)esp_timer_get_time();
  uart_seen = true;
}

// The SDK declares this optional symbol weak in esp_task_wdt.h. Define a
// strong symbol here, linked with the other product watchdog functions.
void IRAM_ATTR esp_task_wdt_isr_user_handler(void) {
  uint32_t now = (uint32_t)esp_timer_get_time();
  uint32_t uart = now - uart_at, idle = now - idle_at;
  uint32_t tasks = 0, age = 0;
  if (uart_seen && uart >= FAST_US) {
    tasks |= RVC_WDT_UART;
    age = uart;
  }
  if (idle_seen && idle >= FAST_US) {
    tasks |= RVC_WDT_IDLE;
    if (idle > age)
      age = idle;
  }
  record(tasks ? tasks : RVC_WDT_UNKNOWN, age, FAST_US);
}

void rvc_watchdog_boot(void) {
  uint32_t magic = rtc.magic;
  rtc.magic = 0;
  uint32_t tasks = rtc.tasks, age = rtc.age_us, limit = rtc.limit_us;
  esp_reset_reason_t reason = esp_reset_reason();
  last = (rvc_watchdog_report_t){0};
  bool fast = reason == ESP_RST_TASK_WDT && limit == FAST_US &&
              (tasks == RVC_WDT_UNKNOWN || tasks == RVC_WDT_UART || tasks == RVC_WDT_IDLE ||
               tasks == (RVC_WDT_UART | RVC_WDT_IDLE));
  bool slow = reason == ESP_RST_PANIC && limit == SLOW_US &&
              (tasks == RVC_WDT_ROBOT || tasks == RVC_WDT_CHIP);
  if (magic == REPORT_MAGIC && (fast || slow) && rtc.check == (REPORT_MAGIC ^ tasks ^ age ^ limit))
    last = (rvc_watchdog_report_t){tasks, age / 1000u, limit / 1000u};
  ESP_ERROR_CHECK(esp_register_freertos_idle_hook_for_cpu(idle_progress, 0));
}

// The hardware TWDT has one shared timeout. The two tasks allowed to block
// longer each own a one-shot, dispatched from the independent esp_timer task.
typedef struct {
  esp_timer_handle_t timer;
  uint32_t task;
  uint32_t at;
} deadline_t;

static deadline_t robot = {.task = RVC_WDT_ROBOT}, chip = {.task = RVC_WDT_CHIP};

static void expired(void *arg) {
  deadline_t *d = arg;
  record(d->task, (uint32_t)esp_timer_get_time() - d->at, SLOW_US);
  esp_system_abort("RVC task watchdog");
}

static void arm(deadline_t *d, const char *name) {
  esp_timer_create_args_t args = {.callback = expired, .arg = d, .name = name};
  ESP_ERROR_CHECK(esp_timer_create(&args, &d->timer));
  d->at = (uint32_t)esp_timer_get_time();
  ESP_ERROR_CHECK(esp_timer_start_once(d->timer, SLOW_US));
}

static void progress(deadline_t *d) {
  uint32_t now = (uint32_t)esp_timer_get_time();
  // Do not renew a late heartbeat even if esp_timer hasn't dispatched yet.
  if (now - d->at >= SLOW_US)
    expired(d);
  ESP_ERROR_CHECK(esp_timer_restart(d->timer, SLOW_US));
  d->at = now;
}

void rvc_watchdog_start(void) {
  arm(&robot, "wd_robot");
  arm(&chip, "wd_chip");
}

void rvc_watchdog_robot_progress(void) { progress(&robot); }
void rvc_watchdog_chip_progress(void) { progress(&chip); }
