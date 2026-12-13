#pragma once
/* The four platform calls of main/factory_entropy.c, for the host: the radio state the
 * bracket asks for, the entropy source it switches, and the generator it reads. */
#include <stddef.h>

typedef int esp_err_t;
#define ESP_OK 0
#define ESP_ERR_WIFI_NOT_INIT 0x3001
typedef int wifi_mode_t;
typedef enum {
  ESP_BT_CONTROLLER_STATUS_IDLE = 0,
  ESP_BT_CONTROLLER_STATUS_INITED,
  ESP_BT_CONTROLLER_STATUS_ENABLED,
} esp_bt_controller_status_t;

esp_err_t esp_wifi_get_mode(wifi_mode_t *mode);
esp_bt_controller_status_t esp_bt_controller_get_status(void);
void bootloader_random_enable(void);
void bootloader_random_disable(void);
void esp_fill_random(void *out, size_t size);
