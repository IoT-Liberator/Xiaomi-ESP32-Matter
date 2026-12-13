/* The entropy bracket (main/factory_entropy.c) against a model of the
 * platform that records every call and fails the test when the generator is read while no
 * entropy source feeds it. */
#include "factory_entropy.h"
#include "support/factory_entropy_platform.h"
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static struct {
  bool wifi_initialised;
  esp_bt_controller_status_t bluetooth;
  bool source_on;
  unsigned enables, disables, reads;
} unit;

esp_err_t esp_wifi_get_mode(wifi_mode_t *mode) {
  *mode = 0;
  return unit.wifi_initialised ? ESP_OK : ESP_ERR_WIFI_NOT_INIT;
}
esp_bt_controller_status_t esp_bt_controller_get_status(void) { return unit.bluetooth; }
void bootloader_random_enable(void) {
  /* The source uses the ADC path the radio needs: never beside it, never twice. */
  assert(!unit.source_on && !unit.wifi_initialised &&
         unit.bluetooth == ESP_BT_CONTROLLER_STATUS_IDLE);
  unit.source_on = true;
  ++unit.enables;
}
void bootloader_random_disable(void) {
  assert(unit.source_on);
  unit.source_on = false;
  ++unit.disables;
}
void esp_fill_random(void *out, size_t size) {
  /* The rule this module exists for. */
  assert(unit.source_on);
  memset(out, 0x5A, size);
  ++unit.reads;
}

int main(void) {
  uint8_t bytes[8];
  /* Outside a bracket nothing is read and nothing is written to the buffer. */
  memset(bytes, 0, sizeof(bytes));
  assert(!factory_entropy_fill(bytes, sizeof(bytes)) && unit.reads == 0 && bytes[0] == 0);
  factory_entropy_close();
  assert(unit.disables == 0);
  /* The bracket. */
  assert(factory_entropy_open() && unit.source_on && unit.enables == 1);
  assert(!factory_entropy_open() && unit.enables == 1);
  assert(factory_entropy_fill(bytes, sizeof(bytes)) && unit.reads == 1 && bytes[7] == 0x5A);
  assert(!factory_entropy_fill(NULL, 4) && unit.reads == 1);
  factory_entropy_close();
  assert(!unit.source_on && unit.disables == 1);
  factory_entropy_close();
  assert(unit.disables == 1);
  assert(!factory_entropy_fill(bytes, sizeof(bytes)) && unit.reads == 1);
  /* It opens again at a later start. */
  assert(factory_entropy_open());
  factory_entropy_close();
  assert(unit.enables == 2 && unit.disables == 2);
  /* Once the radio exists the source is not switched on, in any state of either radio. */
  unit.wifi_initialised = true;
  assert(!factory_entropy_open() && !factory_entropy_fill(bytes, 4));
  unit.wifi_initialised = false;
  unit.bluetooth = ESP_BT_CONTROLLER_STATUS_INITED;
  assert(!factory_entropy_open());
  unit.bluetooth = ESP_BT_CONTROLLER_STATUS_ENABLED;
  assert(!factory_entropy_open() && !factory_entropy_fill(bytes, 4));
  assert(unit.enables == 2 && unit.reads == 1 && !unit.source_on);
  puts("factory entropy tests passed");
  return 0;
}
