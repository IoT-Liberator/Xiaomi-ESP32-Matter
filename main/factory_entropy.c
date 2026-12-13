#include "factory_entropy.h"
#ifdef MIOT_HOST_TEST
#include "tests/support/factory_entropy_platform.h"
#else
#include "bootloader_random.h"
#include "esp_bt.h"
#include "esp_random.h"
#include "esp_wifi.h"
#endif

/* Not "open": that is a function of the C library. */
static bool bracket_open;

bool factory_entropy_open(void) {
  wifi_mode_t mode;
  if (bracket_open || esp_wifi_get_mode(&mode) != ESP_ERR_WIFI_NOT_INIT ||
      esp_bt_controller_get_status() != ESP_BT_CONTROLLER_STATUS_IDLE)
    return false;
  bootloader_random_enable();
  bracket_open = true;
  return true;
}

bool factory_entropy_fill(void *out, size_t size) {
  if (!bracket_open || !out)
    return false;
  esp_fill_random(out, size);
  return true;
}

void factory_entropy_close(void) {
  if (!bracket_open)
    return;
  bootloader_random_disable();
  bracket_open = false;
}
