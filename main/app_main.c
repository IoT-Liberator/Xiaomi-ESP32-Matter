#include "../components/platform/application.h"
#include "miot_product.h"
#include "storage_map.h"
#ifdef MIOT_HOST_TEST
#include "tests/support/ota_boot_platform.h"
#else
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "time_sntp.h"
#endif

static void application_task(void *unused) {
  (void)unused;
#ifndef MIOT_HOST_TEST
  const int64_t start = esp_timer_get_time();
#endif
  for (unsigned tick = 0;; ++tick) {
#ifdef MIOT_HOST_TEST
    product_tick(tick, tick);
    vTaskDelay(1000);
#else
    // A LAN call or TLS handshake can take longer than a second. Boot deadlines
    // follow elapsed time, not the number of passes through this loop.
    product_tick(tick, (unsigned)((esp_timer_get_time() - start) / 1000000));
    for (unsigned slice = 0; slice < 50; ++slice) {
      product_poll();
      vTaskDelay(pdMS_TO_TICKS(20));
    }
#endif
  }
}

void app_main(void) {
  product_begin();
  ESP_ERROR_CHECK(storage_map_init_system());
  if (!product_storage_ready())
    return;
  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());
  time_sync_init();
  if (!product_start())
    return;
#ifndef MIOT_HOST_TEST
  // Same priority as CHIP. Cloud handshakes must yield to the Matter task.
  if (xTaskCreate(application_task, MIOT_TASK_NAME, 8192, NULL, 1, NULL) == pdPASS)
    return;
#endif
  application_task(NULL);
}
