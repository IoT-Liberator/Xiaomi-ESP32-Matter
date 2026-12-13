#include "favorite_speed.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const uint16_t favorite_rpm[FAVORITE_SPEEDS] = {390,  660,  770,  1200, 1250, 1300, 1360, 1410,
                                                1510, 1560, 1600, 1700, 1900, 1980, 2150};

unsigned favorite_nearest(int32_t rpm) {
  unsigned best = 0;
  for (unsigned i = 1; i < FAVORITE_SPEEDS; ++i)
    if (labs((long)rpm - favorite_rpm[i]) < labs((long)rpm - favorite_rpm[best]))
      best = i;
  return best;
}

bool favorite_write_snap(uint16_t siid, uint16_t piid, char *value, size_t size) {
  char *end;
  long rpm;
  if (siid != 10 || piid != 7 || !value || !*value)
    return false;
  rpm = strtol(value, &end, 10);
  if (*end || rpm < 300 || rpm > 2200) /* the MCU's own range: it answers anything else */
    return false;
  unsigned snapped = favorite_rpm[favorite_nearest((int32_t)rpm)];
  if ((long)snapped == rpm)
    return false;
  return snprintf(value, size, "%u", snapped) > 0;
}
