#pragma once
#include "esp_ota_ops.h"
#include "matter_bridge.h"
#include "matter_lifecycle.h"
#include "mcu_link.h"
#include "ota_identity.h"
#include <assert.h>
#ifdef BOOT_HEALTH_HOST_TEST
/* The boot health fixture models the abort of a failed check as a reset of the unit. */
void test_error_check(int result);
#define ESP_ERROR_CHECK(call) test_error_check((call))
#else
#define ESP_ERROR_CHECK(call) assert((call) == ESP_OK)
#endif
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define pdMS_TO_TICKS(ms) (ms)
void vTaskDelay(unsigned);
void time_sync_init(void);
esp_err_t esp_netif_init(void);
esp_err_t esp_event_loop_create_default(void);
bool xiaomi_identity_prepare(void);
void service_manager_tick(void);
bool wifi_broker_boot_ready(void);
bool wifi_broker_network_configured(void);
bool wifi_broker_station_addressed(void);
bool matter_lifecycle_commissioned(void);
bool xiaomi_lan_serving(void);
bool xiaomi_lan_answered(void);
/* The start's steps (docs/UPDATE_PROGRESS.md): the fixture records what reaches the MCU. */
#ifndef ESP_ERR_INVALID_CRC
#define ESP_ERR_INVALID_CRC 0x109
#endif
esp_err_t base_mac_check(void);
/* CONFIG_ESP_MAC_IGNORE_MAC_CRC_ERROR of the image under test. */
extern bool test_mac_crc_ignored;
bool station_join_failed(void);
bool station_has_started(void);
