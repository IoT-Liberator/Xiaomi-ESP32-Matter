#pragma once

#include "purifier_profile.h"

/* Native SIID, PIID pairs in the companion's crates/profiles/src/wire.rs.
 * A 0,0 placeholder means an absent snapshot field and is never polled. */
#if PURIFIER_COMPANION
#define PURIFIER_POWER 2, 1
#define PURIFIER_FAULT 2, 2
#else
#define PURIFIER_POWER 2, 2
#define PURIFIER_FAULT 2, 1
#endif

#if PURIFIER_MODERN
#define PURIFIER_MODE 2, 4
#define PURIFIER_PRESET 2, 5
#define PURIFIER_PM25 3, 4
#define PURIFIER_HUMIDITY 3, 1
#define PURIFIER_TEMPERATURE 3, 7
#define PURIFIER_FILTER_LIFE 4, 1
#define PURIFIER_FILTER_HOURS 4, 3
#define PURIFIER_BUZZER 6, 1
#define PURIFIER_LOCK 8, 1
#define PURIFIER_RPM 9, 1
#define PURIFIER_BRIGHTNESS 13, 2
#if PURIFIER_MEB1
#define PURIFIER_FAVORITE 14, 1
#define PURIFIER_DOOR 0, 0
#define PURIFIER_UNITS 15, 1
#else
#define PURIFIER_FAVORITE 9, 5
#define PURIFIER_DOOR 9, 6
#define PURIFIER_UNITS 14, 1
#endif
#else
#define PURIFIER_MODE 2, 5
#define PURIFIER_PM25 3, 6
#define PURIFIER_HUMIDITY 3, 7
#define PURIFIER_TEMPERATURE 3, 8
#define PURIFIER_FILTER_LIFE 4, 3
#define PURIFIER_FILTER_HOURS 4, 5
#define PURIFIER_BUZZER 5, 1
#define PURIFIER_BRIGHTNESS 6, 1
#define PURIFIER_LOCK 7, 1
#define PURIFIER_FAVORITE 10, 10
#if PURIFIER_ZA1
#define PURIFIER_PRESET 0, 0
#define PURIFIER_RPM 10, 11
#define PURIFIER_DOOR 0, 0
#define PURIFIER_UNITS 16, 1
#else
#define PURIFIER_PRESET 2, 4
#define PURIFIER_RPM 10, 8
#define PURIFIER_DOOR 15, 5
#define PURIFIER_UNITS 15, 12
#endif
#endif

/* What only some controllers have. 0,0 is never polled and reads as absent. */
#if PURIFIER_MB5 || PURIFIER_VB4
#define PURIFIER_TARGET_RPM 9, 4
#define PURIFIER_FILTER_DAYS 4, 4
#elif PURIFIER_COMPANION
#define PURIFIER_TARGET_RPM 0, 0
#define PURIFIER_FILTER_DAYS 0, 0
#else
#define PURIFIER_TARGET_RPM 10, 9
#define PURIFIER_FILTER_DAYS 0, 0
#endif
#if PURIFIER_MODERN
#define PURIFIER_IONIZER 2, 6
#else
#define PURIFIER_IONIZER 0, 0
#endif
