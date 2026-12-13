/* The Wind feature and Identify of the purifier's endpoint (main/matter_fan_map.h). */
#include "matter_fan_map.h"

#include <assert.h>
#include <stdio.h>

int main(void) {
  /* SleepWind only while on, in Sleep and not under the external Auto. */
  assert(fan_wind_setting(true, 1, false) == FAN_WIND_SLEEP);
  assert(fan_wind_setting(false, 1, false) == 0);
  assert(fan_wind_setting(true, 0, false) == 0);
  assert(fan_wind_setting(true, 2, false) == 0);
  assert(fan_wind_setting(true, 1, true) == 0);
  /* SleepWind asks Sleep; 0 asks Auto while Sleep runs and nothing otherwise; NaturalWind is
   * refused. */
  assert(fan_wind_write(FAN_WIND_SLEEP, 0) == FAN_WIND_SLEEP_MODE);
  assert(fan_wind_write(FAN_WIND_SLEEP, FAN_WIND_SLEEP) == FAN_WIND_SLEEP_MODE);
  assert(fan_wind_write(0, FAN_WIND_SLEEP) == FAN_WIND_AUTO_MODE);
  assert(fan_wind_write(0, 0) == FAN_WIND_KEEP);
  assert(fan_wind_write(2, 0) == FAN_WIND_REFUSE);
  assert(fan_wind_write(3, FAN_WIND_SLEEP) == FAN_WIND_REFUSE);
  /* Effects: Blink 1 s, Breathe, Okay and Channel change 2 s. */
  assert(identify_effect_seconds(0) == 1);
  assert(identify_effect_seconds(1) == 2 && identify_effect_seconds(2) == 2);
  assert(identify_effect_seconds(0x0b) == 2);
  /* StopEffect stops the MCU. */
  assert(identify_effect_seconds(0xff) == 0);
  /* Started: the cluster's time goes out. */
  assert(identify_follow(30, 0, 0, false) == 30);
  /* Counting down together, a second apart at most: nothing. */
  assert(identify_follow(29, 30, 0, false) == -1);
  assert(identify_follow(20, 30, 9, false) == -1);
  assert(identify_follow(22, 30, 9, false) == -1);
  /* A client restarted it: the new time goes out. */
  assert(identify_follow(60, 30, 9, false) == 60);
  assert(identify_follow(25, 30, 9, false) == 25);
  /* Stopped early: 0 goes out, once. */
  assert(identify_follow(0, 30, 9, false) == 0);
  assert(identify_follow(0, 0, 0, false) == -1);
  /* Over on both sides: nothing. */
  assert(identify_follow(0, 30, 30, false) == -1);
  assert(identify_follow(0, 30, 31, false) == -1);
  /* An effect runs with the cluster's time at 0: not stopped. */
  assert(identify_follow(0, 2, 0, true) == -1);
  /* Identify asked during an effect. */
  assert(identify_follow(10, 2, 0, true) == 10);
  /* A one-second request while idle goes out. */
  assert(identify_follow(1, 0, 0, false) == 1);
  assert(identify_follow(1, 30, 40, false) == 1);
  /* The cluster a second behind at the end of a request: no new chirp. */
  assert(identify_follow(1, 30, 30, false) == -1);
  assert(identify_follow(1, 30, 31, false) == -1);
  puts("Fan map tests passed");
}
