#include "../../components/platform/application.h"
#include "ble_policy.h"
#include "lan_service.h"
#include "matter_factory.h"
#include "miot_product.h"
#include "xiaomi_identity.h"
/* Mi Robot Vacuum-Mop Essential (mijia.vacuum.v2): a Matter Robotic Vacuum Cleaner on the
 * robot's ESP32. The MCU keeps all of the robot; this image only translates (robot/README.md). */
#include "esp_heap_caps.h"
#include "esp_log_write.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "matter_rvc.h"
#include "rvc_console.h"
#include "rvc_watchdog.h"
#if CONFIG_ENABLE_OTA_REQUESTOR && !RVC_BENCH_J1
#include "rvc_ota.h"
#endif
#include "miot_uart.h"
#include "robot_link.h"

/* Diagnostic build for the isolated MJSTG1 Wi-Fi board. No unit data on UART0. */
static void memory_sample(const char *phase) {
  RVC_LOG(D, "RVC-B9 %s t_ms=%u heap=%u min=%u largest=%u", phase,
          (unsigned)(esp_timer_get_time() / 1000),
          (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
          (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT),
          (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
}

static int stack_min(const char *name) {
  TaskHandle_t task = xTaskGetHandle(name);
  return task ? (int)uxTaskGetStackHighWaterMark(task) : -1;
}

static void bench_report(void) {
  miot_diagnostics_t diag = {0};
  miot_uart_get_diagnostics(&diag);
  rvc_miot_t snapshot;
  robot_link_snapshot(&snapshot);
  memory_sample("tick");
  RVC_LOG(D, "RVC-MEM ble_off=%u internal=%u internal_min=%u largest=%u",
          (unsigned)ble_policy_off(),
          (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
          (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
          (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
#ifdef MIOT_UART_STATS
  RVC_LOG(D, "RVC-UART rx=%u tx=%u polls=%u fifo=%u full=%u parity=%u frame=%u break=%u",
          (unsigned)diag.rx_lines, (unsigned)diag.tx_lines, (unsigned)diag.polls,
          (unsigned)diag.fifo_overflow, (unsigned)diag.buffer_full, (unsigned)diag.parity_errors,
          (unsigned)diag.frame_errors, (unsigned)diag.breaks);
#endif
  RVC_LOG(D, "RVC-B9 stack_min robot=%d miot_ascii=%d CHIP=%d wifi=%d", stack_min("robot"),
          stack_min("miot_ascii"), stack_min("CHIP"), stack_min("wifi"));
  RVC_LOG(D, "RVC-B9 miot have=0x%x queue=%u readback=%u abandoned=%u rx_err=%u",
          (unsigned)snapshot.have, (unsigned)diag.queue_depth, (unsigned)diag.readback_seen,
          (unsigned)diag.abandoned_reads, (unsigned)diag.rx_errors);
}

#if RVC_BENCH_J1
/* Stock may have saved SoftAP mode. Initialize the driver without importing
 * its NVS settings. CHIP owns netif creation and the subsequent Wi-Fi start. */
static void bench_wifi_sta(void) {
  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  cfg.nvs_enable = 0;
  ESP_ERROR_CHECK(esp_wifi_init(&cfg));
  ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
}

#endif

void product_tick(unsigned tick, unsigned elapsed_seconds) {
  (void)elapsed_seconds;
  switch (robot_link_take_lifecycle()) {
  case MIOT_LIFE_REBOOT:
    RVC_LOG(W, "Restarting ESP32");
    robot_link_lifecycle_finished();
    esp_restart();
    break;
  case MIOT_LIFE_FACTORY_RESET:
    robot_link_lifecycle_finished();
    rvc_lan_stop();
    matter_rvc_factory_reset();
    break;
  case MIOT_LIFE_COMMISSION:
  case MIOT_LIFE_NONE:
  default:
    break;
  }
  matter_rvc_tick();
  if (tick % 10 == 0)
    bench_report();
  rvc_lan_tick();
#if CONFIG_ENABLE_OTA_REQUESTOR && !RVC_BENCH_J1
  rvc_ota_tick(elapsed_seconds);
#endif
}

#if !RVC_BENCH_J1
bool rvc_schedule_wifi_restart(void) {
  if (!miot_uart_schedule_lifecycle(MIOT_LIFE_REBOOT))
    return false;
  RVC_LOG(I, "Last Matter fabric removed, Wi-Fi forgotten");
  return true;
}
#endif

void product_poll(void) {
  rvc_lan_poll();
  rvc_watchdog_robot_progress();
}

/* Stock SDK log payloads can contain network names, IPs and peer identifiers.
 * Only the public robot diagnostics go to the board console. */
static int quiet_sdk(const char *format, va_list args) {
  (void)format;
  (void)args;
  return 0;
}

void product_begin(void) {
  esp_log_set_vprintf(quiet_sdk);
#if CONFIG_ENABLE_OTA_REQUESTOR && !RVC_BENCH_J1
  rvc_ota_begin();
#endif
#if !RVC_BENCH_J1
  (void)xiaomi_identity_prepare();
#endif
  /* The manufacturer's partition table stays (docs/STORAGE_MAP.md): Matter keeps its data where
   * the 3H image keeps it, in the `coredump` partition. */
  RVC_LOG(I, "RVC-B9 MJSTG1 reset=%d", (int)esp_reset_reason());
  rvc_watchdog_boot();
  rvc_watchdog_report_t report = rvc_watchdog_last();
  if (report.tasks)
    RVC_LOG(E, "RVC-B9 watchdog tasks=%u age_ms=%u timeout_ms=%u", (unsigned)report.tasks,
            (unsigned)report.age_ms, (unsigned)report.timeout_ms);
#ifdef RVC_BENCH_AMICRO
  RVC_LOG(I, "RVC-LAB synthetic_amicro uart1=off");
#endif
  memory_sample("entry");
}

static bool startup_failed(void) {
#if CONFIG_ENABLE_OTA_REQUESTOR && !RVC_BENCH_J1
  rvc_ota_fail();
#endif
  return false;
}

bool product_storage_ready(void) {
#if CONFIG_ENABLE_OTA_REQUESTOR && !RVC_BENCH_J1
  rvc_ota_storage_ready();
#endif
  // Register device storage and create the Matter record before enabling any radio.
  if (!matter_factory_ready()) {
    RVC_LOG(E, "RVC-B9 factory_failed");
    return startup_failed();
  }
  memory_sample("storage");
  return true;
}

bool product_start(void) {
  if (!robot_link_init() || !robot_link_start()) {
    RVC_LOG(E, "RVC-B9 uart1_failed");
    return startup_failed();
  }
  memory_sample("uart1");
#if RVC_BENCH_J1
  bench_wifi_sta();
  memory_sample("wifi_sta");
#endif
  if (!matter_rvc_start()) {
    RVC_LOG(E, "RVC-B9 matter_start_failed");
    return startup_failed();
  }
  memory_sample("matter_ep1");
  return true;
}
