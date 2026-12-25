#include "../../components/platform/application.h"
#include "miot_product.h"
#ifdef MIOT_HOST_TEST
#include "tests/support/ota_boot_platform.h"
#else
#include "diag_journal.h"
#include "esp_efuse.h"
#include "esp_efuse_table.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_rom_efuse.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "matter_bridge.h"
#include "matter_lifecycle.h"
#include "mcu_auto.h"
#include "mcu_link.h"
#include "miot_uart_ext.h"
#include "purifier_particles.h"
#include "service_manager.h"
#include <string.h>
#if CONFIG_MCU_MIIO_EXT && PURIFIER_WITH_RAW_LOADER
#include "stm32_update.h"
#endif
#if PURIFIER_UNIFIED
#include "purifier_select.h"
#endif
#include "time_sntp.h"
#include "wifi_broker_platform.h"
#include "xiaomi_identity.h"
#include "xiaomi_policy.h"
#include "xiaomi_services.h"

#endif
#include "boot_health.h"
#include "storage_map.h"
#ifndef MIOT_HOST_TEST
#include "esp_timer.h"
#endif
#include "update_progress.h"

#ifdef MIOT_HOST_TEST
#define MAC_CRC_IGNORED test_mac_crc_ignored
#elif CONFIG_ESP_MAC_IGNORE_MAC_CRC_ERROR
#define MAC_CRC_IGNORED true
#else
#define MAC_CRC_IGNORED false
#endif

/* Shows the step of a start after an update (docs/UPDATE_PROGRESS.md), on a trial image only: a
 * normal start shows the network's state and nothing else. The MCU only reads the step it finds
 * at its next poll: it gets up to wait_ms to read this one, and the start goes on either way. */
static void show_step(bool showing, const update_start_t *steps, unsigned wait_ms) {
  if (!showing)
    return;
  (void)mcu_link_progress(update_progress_start(steps));
  for (unsigned waited = 0; waited < wait_ms && mcu_link_progress(MCU_PROGRESS_POLL); waited += 50)
    vTaskDelay(pdMS_TO_TICKS(50));
}

#ifndef MIOT_HOST_TEST
static volatile bool station_up;
static bool station_has_started(void) { return station_up; }
/* The base MAC's own CRC in eFuse block 0, checked here and not by esp_efuse_mac_get_default(),
 * which says ESP_OK for a wrong CRC in an image built with CONFIG_ESP_MAC_IGNORE_MAC_CRC_ERROR:
 * the start never shows the CRC as holding when it does not (docs/UPDATE_PROGRESS.md, 52). The
 * Xiaomi identity is validated separately, with its own record CRC (main/xiaomi_identity.c). */
static esp_err_t base_mac_check(void) {
  uint8_t mac[6], crc = 0;
  if (esp_efuse_read_field_blob(ESP_EFUSE_MAC_FACTORY, mac, 48) != ESP_OK ||
      esp_efuse_read_field_blob(ESP_EFUSE_MAC_FACTORY_CRC, &crc, 8) != ESP_OK)
    return ESP_FAIL;
  return esp_rom_efuse_mac_address_crc8(mac, 6) == crc ? ESP_OK : ESP_ERR_INVALID_CRC;
}
/* The station's DHCP host name, as the stock firmware gives it, set before the first DHCP
 * request: routers list the unit as they did before (main/xiaomi_policy.h). */
static void station_started(void *arg, esp_event_base_t base, int32_t id, void *data) {
  static char name[40];
  uint8_t mac[6];
  esp_netif_t *station = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  (void)arg, (void)base, (void)id, (void)data;
  station_up = true;
  if (station && esp_wifi_get_mac(WIFI_IF_STA, mac) == ESP_OK &&
      xiaomi_hostname(MIOT_PRODUCT_MODEL, mac, name, sizeof(name)) &&
      esp_netif_set_hostname(station, name) != ESP_OK)
    ESP_LOGW("app", "The station's host name could not be set");
}
#endif

/* What the start hands over to the xiaomi task. */
static struct {
  bool matter_started, pending_verify, showing, released;
  update_start_t steps;
} run;

void product_poll(void) {
#ifndef MIOT_HOST_TEST
  if (run.matter_started) {
    (void)xiaomi_lan_poll();
    (void)xiaomi_cloud_poll();
  }
#endif
}

void product_tick(unsigned tick, unsigned elapsed_seconds) {
#if PURIFIER_UNIFIED && !defined(MIOT_HOST_TEST)
  purifier_select_correct();
#endif
  matter_lifecycle_service(run.matter_started);
#if CONFIG_MCU_MIIO_EXT && !defined(MIOT_HOST_TEST)
  if (run.matter_started) {
    miot_ext_info_t info;
    miot_uart_ext_info(&info);
    const particles_seen_t seen = {.pm1 = info.has_pm1,
                                   .pm10 = info.has_pm10,
                                   .pm25_only = info.serial[0] || !strcmp(info.sensor, "H43")};
    /* The restart waits for an idle link, and is refused during an update. */
    if (purifier_particles_changed(&seen, !run.pending_verify && !matter_lifecycle_pairing(),
                                   elapsed_seconds))
      (void)mcu_link_schedule_lifecycle(MIOT_LIFE_REBOOT);
    const mcu_auto_seen_t controller = {.original = miot_uart_ext_state(NULL) == MIOT_EXT_ABSENT &&
                                                    mcu_link_readback_healthy(),
                                        .version = info.version};
    mcu_auto_tick(&controller,
                  !run.pending_verify && !matter_lifecycle_pairing() &&
                      wifi_broker_station_addressed(),
                  elapsed_seconds);
  }
#endif
  if (tick % 5 == 0 && !mcu_link_poll())
    ESP_LOGW("app", "Snapshot not queued (busy or link desynchronized)");
  if (run.matter_started)
    matter_runtime_poll();
  /* LAN, Cloud and SNTP as the plan requires them (docs/SERVICE_LIFECYCLE.md). */
  if (run.matter_started)
    service_manager_tick();
  if (run.pending_verify) {
    /* A trial image is kept only if the unit works and its owner can still reach it without a
     * cable (main/boot_health_core.h). At a deadline this restarts or gives the unit back. */
    const boot_health_evidence_t evidence = {
        .local = run.matter_started && wifi_broker_boot_ready() && mcu_link_readback_healthy() &&
                 !mcu_link_desynchronized(),
        .configured = wifi_broker_network_configured(),
        .addressed = wifi_broker_station_addressed(),
        .fabric = run.matter_started && matter_lifecycle_commissioned(),
        .lan = xiaomi_lan_serving(),
        .answered = xiaomi_lan_answered(),
        .window = run.matter_started && matter_lifecycle_window_open(),
    };
    boot_health_wait_t missing = boot_health_tick(&evidence, elapsed_seconds);
    run.pending_verify = boot_health_pending();
    /* The step's order (main/update_progress.c) puts each of these after the one before. */
    run.steps.station_started = station_has_started();
    run.steps.station_ready = wifi_broker_boot_ready();
    run.steps.configured = evidence.configured;
    run.steps.addressed = evidence.addressed;
    run.steps.working = evidence.local;
    run.steps.waiting_owner = missing == BOOT_HEALTH_REQUEST;
    run.steps.confirmed = !run.pending_verify;
    run.steps.kept = boot_health_kept();
    /* 100, or the kept step, is the last one: once the MCU has polled it (at most 5 s), the
     * network's state is shown again. A MAC CRC error stays shown. */
    bool last = (run.steps.confirmed || run.steps.kept) &&
                !(run.steps.mac_crc_error && !run.steps.mac_crc_ignored);
    show_step(run.showing, &run.steps, last ? 5000 : 0);
    if (run.showing && last) {
      run.showing = false;
      (void)mcu_link_progress(MCU_PROGRESS_END);
    }
    /* Confirmed, or kept because there is nothing to go back to (main/boot_health.h): an
     * update is then the way out, so updates are let in. */
    if ((run.steps.confirmed || run.steps.kept) && !run.released) {
      run.released = true;
      mcu_link_maintenance_blocked(false);
    }
  }
}

void product_begin(void) {
#ifndef MIOT_HOST_TEST
  /* First: the start and every later warning go to the journal a mounted unit can be asked
   * for (main/diag_journal.h). */
  diag_init();
  /* esp_matter prints every attribute write at INFO: hundreds of lines a minute on a bench
   * build, which bury the unit's own. Its warnings and errors stay. */
  esp_log_level_set("esp_matter_attribute", ESP_LOG_WARN);
#endif
  /* Counts this start before anything below can fail (main/boot_health.h). */
  boot_health_begin();
  (void)xiaomi_identity_prepare();
}

bool product_storage_ready(void) {
  boot_health_storage_ready();
  return true;
}

bool product_start(void) {
#ifndef MIOT_HOST_TEST
  (void)esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_START, station_started, NULL);
#endif
#if PURIFIER_UNIFIED && !defined(MIOT_HOST_TEST)
  purifier_select();
#endif
  bool pending_verify = boot_health_pending();
  bool uart_initialized = mcu_link_init();
  if (uart_initialized)
    mcu_link_maintenance_blocked(pending_verify);
  if (!uart_initialized || !mcu_link_start()) {
    ESP_LOGE("app", "UART1 init failed");
    if (pending_verify)
      boot_health_fail();
    return false;
  }
#if PURIFIER_UNIFIED && !defined(MIOT_HOST_TEST)
  /* Without a model there is no Matter node to build. The controller names it when it starts, and
   * product_tick() then restarts into it. */
  if (purifier_id == PURIFIER_ID_UNKNOWN) {
    run.pending_verify = pending_verify;
    return true;
  }
#endif
#if !defined(MIOT_HOST_TEST) && CONFIG_MCU_MIIO_EXT && PURIFIER_WITH_RAW_LOADER
  /* First of all: the bootloader may listen for only a few seconds after a power cut. */
  if (PURIFIER_RAW_LOADER && !pending_verify)
    stm32_update_resume();
#endif
  /* The first step goes out as soon as the UART runs, before anything that can fail later. */
  update_start_t steps = {0};
  bool showing = pending_verify;
  show_step(showing, &steps, 1000);
  /* The base MAC's eFuse CRC, read here so that a failure is shown before the Wi-Fi start reads
   * it again. The check itself, and what the system does on a failure, are unchanged. */
  steps.mac_crc_error = base_mac_check() == ESP_ERR_INVALID_CRC;
  steps.mac_crc_ignored = MAC_CRC_IGNORED;
  steps.mac_read = true;
  show_step(showing, &steps, steps.mac_crc_error ? 1500 : 0);
  mcu_link_start_heartbeat();
  steps.matter_started = true;
  show_step(showing, &steps, 0);
  run.matter_started = matter_runtime_start();
  if (!run.matter_started)
    ESP_LOGE("app", "Matter start failed");
  run.pending_verify = pending_verify;
  run.steps = steps;
  run.showing = showing;
  run.released = false;
  return true;
}
