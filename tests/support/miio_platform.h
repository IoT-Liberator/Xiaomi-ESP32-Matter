#pragma once
#include "boot_health.h"
extern "C" {
#include "miot_map_3h.h"
}
#include <arpa/inet.h>
#include <cstdint>
#include <cstring>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#define ESP_OK 0
#define CHIP_NO_ERROR 0
#define NVS_READONLY 0
#define ESP_MAC_WIFI_STA 0
#define pdPASS 1
#define pdMS_TO_TICKS(x) (x)
#define ESP_LOGI(...) ((void)0)
using nvs_handle_t = int;
inline bool test_schedule_failure, test_uart_busy;
inline unsigned test_uart_batches, test_uart_properties, test_manual;
inline miot_outcome_t test_outcome = MIOT_DONE;
inline miot_property_t test_last[MIOT_BATCH_MAX];
inline size_t test_last_count;
inline void matter_features_manual() { ++test_manual; }
inline const char *test_boot = "confirmed";
// The boot health check (main/boot_health.h) and the MCU link's restart, as far as the owner's
// maintenance requests use them.
inline bool test_pending, test_select_fails, test_restart_refused;
inline int test_other = 0; // boot_health_other_t
inline unsigned test_restarts, test_selections, test_other_calls;
extern "C" {
inline const char *boot_health_report(void) { return test_boot; }
inline bool boot_health_pending(void) { return test_pending; }
inline bool test_forgot;
inline boot_health_other_t boot_health_other(char *version) {
  ++test_other_calls;
  memset(version, 0, 33);
  strcpy(version, "synthetic 1.0");
  return test_pending ? BOOT_HEALTH_OTHER_TRIAL : (boot_health_other_t)test_other;
}
inline bool boot_health_select_other(bool stock) {
  test_forgot = stock;
  ++test_selections;
  return !test_select_fails;
}
inline bool mcu_link_schedule_lifecycle(miot_lifecycle_action_t action) {
  if (test_restart_refused || action != MIOT_LIFE_REBOOT)
    return false;
  ++test_restarts;
  return true;
}
}
namespace chip {
namespace DeviceLayer {
struct FakePlatform {
  int ScheduleWork(void (*fn)(intptr_t), intptr_t value) {
    if (test_schedule_failure)
      return -1;
    fn(value);
    return 0;
  }
};
inline FakePlatform &PlatformMgr() {
  static FakePlatform platform;
  return platform;
}
} // namespace DeviceLayer
} // namespace chip
inline int64_t esp_timer_get_time() { return 1000000; }
// The link, the MCU and the memory as miIO.info and _otc.info report them.
#define MALLOC_CAP_8BIT 4
struct wifi_ap_record_t {
  uint8_t bssid[6];
  uint8_t ssid[33];
  int8_t rssi;
};
inline bool test_associated = true;
inline int8_t test_rssi = -61;
inline const char *test_mcu_version = "0100";
inline int esp_wifi_sta_get_ap_info(wifi_ap_record_t *ap) {
  if (!test_associated)
    return -1;
  memset(ap, 0, sizeof(*ap));
  memcpy(ap->ssid, "home-network", 13);
  memset(ap->bssid, 0xab, sizeof(ap->bssid));
  ap->rssi = test_rssi;
  return ESP_OK;
}
inline size_t heap_caps_get_free_size(uint32_t) { return 51234; }
extern "C" inline bool mcu_link_mcu_version(char out[5]) {
  out[0] = 0;
  if (!test_mcu_version)
    return false;
  memcpy(out, test_mcu_version, 5);
  return true;
}
inline uint32_t esp_random() { return 123; }
inline int esp_read_mac(uint8_t *mac, int) {
  memset(mac, 0, 6);
  return 0;
}
struct FakeApp {
  const char *version = "0.5.0";
};
inline const FakeApp *esp_app_get_description() {
  static FakeApp app;
  return &app;
}
inline void vTaskDelay(unsigned) {}
inline void vTaskDelete(void *) {}
inline int xTaskCreate(void (*)(void *), const char *, unsigned, void *, unsigned, void *) {
  return 0;
}
inline int nvs_open_from_partition(const char *, const char *, int, int *) { return -1; }
inline int nvs_get_u64(int, const char *, uint64_t *) { return -1; }
inline int nvs_get_blob(int, const char *, void *, size_t *) { return -1; }
inline void nvs_close(int) {}
