#include "matter_fan_map.h"

uint8_t fan_wind_setting(bool power_on, uint8_t mode, bool external_auto) {
  return power_on && mode == 1 && !external_auto ? FAN_WIND_SLEEP : 0;
}

fan_wind_write_t fan_wind_write(uint8_t value, uint8_t current) {
  if (value & ~FAN_WIND_SLEEP)
    return FAN_WIND_REFUSE;
  if (value)
    return FAN_WIND_SLEEP_MODE;
  return current & FAN_WIND_SLEEP ? FAN_WIND_AUTO_MODE : FAN_WIND_KEEP;
}

uint16_t identify_effect_seconds(uint8_t effect) {
  if (effect == 0xff) /* StopEffect: stop the MCU now. */
    return 0;
  return effect == 0 ? 1 : 2;
}

int32_t identify_follow(uint16_t time, uint16_t sent, uint32_t elapsed, bool effect) {
  uint32_t expected = sent > elapsed ? sent - elapsed : 0;
  if (time == 0)
    return expected && !effect ? 0 : -1;
  /* Idle (nothing sent, or the last request is over by more than the one
   * second of drift allowed): any time is a new request, 1 s included. */
  if (!expected && (!sent || elapsed > (uint32_t)sent + 1))
    return time;
  return time > expected + 1 ? time : -1;
}
