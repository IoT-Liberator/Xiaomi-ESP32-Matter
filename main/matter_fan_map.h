#pragma once
/* What the purifier's Fan Control Wind feature and its Identify cluster mean for the MCU
 * (docs/MATTER_FEATURES.md). Pure, for the host tests; main/matter_runtime.cpp applies it. */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* WindBitmap: SleepWind, the only one supported. */
#define FAN_WIND_SLEEP 1u

/* WindSetting for the MCU's state: SleepWind if and only if it is on and in Sleep (mode 1), the
 * external Auto not running. */
uint8_t fan_wind_setting(bool power_on, uint8_t mode, bool external_auto);

typedef enum {
  FAN_WIND_REFUSE, /* a bit that is not SleepWind */
  FAN_WIND_KEEP,   /* nothing to send */
  FAN_WIND_SLEEP_MODE,
  FAN_WIND_AUTO_MODE,
} fan_wind_write_t;
/* A client's write of `value` while the WindSetting is `current`: SleepWind asks Sleep, 0 asks
 * Auto while Sleep runs. */
fan_wind_write_t fan_wind_write(uint8_t value, uint8_t current);

/* Seconds the MCU identifies for an Identify TriggerEffect (Blink 1 s, the others 2 s). */
uint16_t identify_effect_seconds(uint8_t effect);
/* The value to send to the MCU (91:21), or -1 for none. The cluster's IdentifyTime is `time`; the
 * MCU was last sent `sent` s, `elapsed` s ago, for an effect when `effect`. The MCU does not say
 * what is left, so a cluster that is ahead of the MCU's count was restarted by a client. */
int32_t identify_follow(uint16_t time, uint16_t sent, uint32_t elapsed, bool effect);

#ifdef __cplusplus
}
#endif
