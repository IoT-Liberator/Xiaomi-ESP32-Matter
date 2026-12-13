#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* The MCU's favorite speeds (stock v17 list, rpm); MIIO 10:10 is a position in it. */
#define FAVORITE_SPEEDS 15
extern const uint16_t favorite_rpm[FAVORITE_SPEEDS];
/* The position whose speed is nearest `rpm` (the lower one on a tie). */
unsigned favorite_nearest(int32_t rpm);
/* A MIIO write of a free favorite speed (10:7, an integer the MCU accepts: 300-2200 rpm) is
 * turned into the speed of the nearest position, so that the MCU, Matter (10:10) and what the MCU
 * keeps stay on one of the 15. `value` is the write's lexical value, rewritten in place; true when
 * it was changed. Any other write, or a value the MCU would refuse, is left as it is. */
bool favorite_write_snap(uint16_t siid, uint16_t piid, char *value, size_t size);
#ifdef __cplusplus
}
#endif
