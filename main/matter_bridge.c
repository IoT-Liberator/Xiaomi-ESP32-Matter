#include "matter_bridge.h"
#include "mcu_link.h"

uint8_t matter_bridge_percent_to_speed(uint8_t percent) {
  return purifier_percent_to_speed(percent);
}
uint8_t matter_bridge_speed_to_percent(uint8_t speed) { return purifier_speed_to_percent(speed); }
bool matter_bridge_speed(uint8_t speed) { return mcu_link_set_speed(speed); }
bool matter_bridge_percent(uint8_t percent) {
  return percent <= 100 && matter_bridge_speed(matter_bridge_percent_to_speed(percent));
}
void matter_bridge_snapshot(purifier_snapshot_t *out) { mcu_link_snapshot(out); }
