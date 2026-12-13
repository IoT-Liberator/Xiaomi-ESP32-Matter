// The hardware TWDT interrupt is injected. Real product code attributes it,
// arms the slow timers and consumes the retained report on simulated boots.
#include <assert.h>
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define IRAM_ATTR
#define RTC_NOINIT_ATTR
#define ESP_ERROR_CHECK(call) assert((call) == 0)
typedef enum {
  ESP_RST_TASK_WDT,
  ESP_RST_PANIC,
  ESP_RST_INT_WDT,
  ESP_RST_POWERON,
  ESP_RST_SW,
  ESP_RST_BROWNOUT,
} esp_reset_reason_t;

typedef struct {
  void (*callback)(void *);
  void *arg;
  const char *name;
} esp_timer_create_args_t;
typedef struct {
  esp_timer_create_args_t args;
  int64_t due;
} test_timer_t;
typedef test_timer_t *esp_timer_handle_t;
static test_timer_t timers[2];
static unsigned count;
static bool (*idle)(void);
static int64_t now;
static esp_reset_reason_t reason;
static jmp_buf panic;

static int64_t esp_timer_get_time(void) { return now; }
static esp_reset_reason_t esp_reset_reason(void) { return reason; }
static int esp_register_freertos_idle_hook_for_cpu(bool (*fn)(void), unsigned core) {
  assert(!core);
  idle = fn;
  return 0;
}
static int esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *out) {
  assert(count < 2 && args->callback);
  *out = &timers[count++];
  **out = (test_timer_t){.args = *args};
  return 0;
}
static int esp_timer_start_once(esp_timer_handle_t t, uint64_t delay) {
  assert(!t->due && delay == 60000000);
  t->due = now + delay;
  return 0;
}
static int esp_timer_restart(esp_timer_handle_t t, uint64_t delay) {
  assert(t->due > now && delay == 60000000);
  t->due = now + delay;
  return 0;
}
static _Noreturn void esp_system_abort(const char *msg) {
  assert(!strcmp(msg, "RVC task watchdog"));
  longjmp(panic, 1);
}

#include "rvc_watchdog.c"

static void boot(esp_reset_reason_t why, uint32_t mask, uint32_t age, uint32_t limit) {
  reason = why;
  uart_seen = idle_seen = false; // BSS clears across reset. RTC survives.
  count = 0;
  rvc_watchdog_boot();
  rvc_watchdog_report_t r = rvc_watchdog_last();
  assert(r.tasks == mask && r.age_ms == age && r.timeout_ms == limit);
  assert(!rtc.magic && idle);
}

static void fast(void) {
  assert(FAST_US == 10000000);
  boot(ESP_RST_POWERON, 0, 0, 0);
  esp_task_wdt_isr_user_handler();
  boot(ESP_RST_TASK_WDT, 128, 0, 10000); // No evidence before registration.
  now = UINT32_MAX - 1000000;
  rvc_watchdog_uart_progress();
  now += FAST_US - 1;
  assert(idle());
  esp_task_wdt_isr_user_handler();
  boot(ESP_RST_TASK_WDT, 128, 0, 10000); // Never accuse at 9.999999 s.
  now = UINT32_MAX - 1000000;
  rvc_watchdog_uart_progress();
  now += FAST_US;
  assert(idle());
  esp_task_wdt_isr_user_handler();
  boot(ESP_RST_TASK_WDT, 1, 10000, 10000);
  boot(ESP_RST_TASK_WDT, 0, 0, 0); // Consumed exactly once.

  assert(idle());
  now += FAST_US;
  rvc_watchdog_uart_progress();
  esp_task_wdt_isr_user_handler();
  boot(ESP_RST_TASK_WDT, 2, 10000, 10000);
  rvc_watchdog_uart_progress();
  now += 3500;
  assert(idle());
  now += FAST_US;
  esp_task_wdt_isr_user_handler();
  boot(ESP_RST_TASK_WDT, 3, 10003, 10000); // Both, oldest missing progress.
}

static void slow(bool stop_chip, bool late_feed) {
  now = UINT32_MAX - 1000000;
  rvc_watchdog_start();
  assert(count == 2);
  // Five minutes of ordinary polls without a single peer or network event.
  for (int i = 1; i <= 15000; ++i) {
    now += 20000;
    assert(idle());
    rvc_watchdog_uart_progress();
    rvc_watchdog_robot_progress();
    if (!(i % 50))
      rvc_watchdog_chip_progress();
    assert(!rtc.magic);
  }
  now += SLOW_US - 1;
  void (*live)(void) = stop_chip ? rvc_watchdog_robot_progress : rvc_watchdog_chip_progress;
  live();
  assert(!rtc.magic && timers[0].due > now && timers[1].due > now);
  ++now;
  live();
  if (!setjmp(panic)) {
    if (late_feed) {
      (stop_chip ? rvc_watchdog_chip_progress : rvc_watchdog_robot_progress)();
    } else {
      for (unsigned i = 0; i < count; ++i)
        if (timers[i].due <= now)
          timers[i].args.callback(timers[i].args.arg);
    }
    assert(!"stalled task did not abort");
  }
  boot(ESP_RST_PANIC, stop_chip ? 8 : 4, 60000, 60000);
  boot(ESP_RST_PANIC, 0, 0, 0);
}

static void discard(void) {
  esp_reset_reason_t unrelated[] = {ESP_RST_POWERON, ESP_RST_SW, ESP_RST_BROWNOUT, ESP_RST_INT_WDT,
                                    ESP_RST_PANIC};
  for (unsigned i = 0; i < sizeof(unrelated) / sizeof(unrelated[0]); ++i) {
    record(RVC_WDT_UART, FAST_US, FAST_US);
    boot(unrelated[i], 0, 0, 0);
    boot(ESP_RST_TASK_WDT, 0, 0, 0);
  }
  record(RVC_WDT_ROBOT, SLOW_US, SLOW_US);
  boot(ESP_RST_TASK_WDT, 0, 0, 0);
  record(RVC_WDT_ROBOT, SLOW_US, SLOW_US);
  rtc.age_us ^= 1;
  boot(ESP_RST_PANIC, 0, 0, 0);
  record(RVC_WDT_CHIP, SLOW_US, SLOW_US);
  rtc.magic = 0;
  boot(ESP_RST_PANIC, 0, 0, 0);
}

int main(void) {
  fast();
  slow(true, false);
  slow(false, false);
  slow(true, true);
  slow(false, true);
  discard();
  puts("PASS RVC watchdog: UART/IDLE attribution 10s, robot/CHIP expiry 60s, RTC reset filtering");
}
