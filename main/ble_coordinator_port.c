/* The coordinator's lock, clock and timer on the unit. The timer is a NimBLE callout on the
 * host's own event queue: what it starts runs in the NimBLE host task, as the events do. And
 * what the vendor's side needs of the unit. */
#include "ble_coordinator.h"
#include "esp_app_desc.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "host/ble_hs.h"
#include "miot_uart.h"
#include "nimble/nimble_port.h"
#include "wifi_broker_platform.h"
#include "xiaomi_services.h"

static StaticSemaphore_t lock_storage;
static SemaphoreHandle_t lock;
static struct ble_npl_callout callout;

static void fired(struct ble_npl_event *event) {
  (void)event;
  ble_coordinator_timer();
}

bool ble_coordinator_port_init(void) {
  lock = xSemaphoreCreateRecursiveMutexStatic(&lock_storage);
  return lock != NULL &&
         ble_npl_callout_init(&callout, nimble_port_get_dflt_eventq(), fired, NULL) == 0;
}

void ble_coordinator_port_lock(void) { (void)xSemaphoreTakeRecursive(lock, portMAX_DELAY); }

void ble_coordinator_port_unlock(void) { (void)xSemaphoreGiveRecursive(lock); }

uint32_t ble_coordinator_port_now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

void ble_coordinator_port_arm(uint32_t delay_ms) {
  ble_npl_time_t ticks = ble_npl_time_ms_to_ticks32(delay_ms);
  /* A wait shorter than one tick is still a wait. */
  (void)ble_npl_callout_reset(&callout, ticks == 0 ? 1 : ticks);
}

void ble_coordinator_port_disarm(void) { ble_npl_callout_stop(&callout); }

void ble_coordinator_port_random(void *buffer, size_t size) { esp_fill_random(buffer, size); }

void ble_coordinator_port_ble_config(uint16_t *product, uint16_t *version) {
  miot_uart_ble_config(product, version);
}

const char *ble_coordinator_port_firmware_version(void) {
  return esp_app_get_description()->version;
}

bool ble_coordinator_port_wifi_mac(uint8_t mac[6]) {
  return esp_read_mac(mac, ESP_MAC_WIFI_STA) == ESP_OK;
}

void ble_coordinator_port_provision(const xiaomi_ble_net_candidate_t *candidate,
                                    const uint8_t token[12]) {
  threeh_wifi_xiaomi_start(candidate, token);
}

void ble_coordinator_port_provision_cancel(void) { threeh_wifi_xiaomi_cancel(); }

uint8_t ble_coordinator_port_provision_status(void) {
  uint8_t status = threeh_wifi_xiaomi_status();
  return status == XIAOMI_BLE_NET_STATUS_ADDRESSED && xiaomi_cloud_online()
             ? XIAOMI_BLE_NET_STATUS_CLOUD
             : status;
}
