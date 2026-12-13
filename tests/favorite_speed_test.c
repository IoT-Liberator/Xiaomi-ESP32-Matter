#include "favorite_speed.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const char *snap(const char *in, uint16_t siid, uint16_t piid, bool changed) {
  static char value[24];
  snprintf(value, sizeof value, "%s", in);
  assert(favorite_write_snap(siid, piid, value, sizeof value) == changed);
  return value;
}

int main(void) {
  /* Every speed of the list is its own position, and the ends of the MCU's range. */
  for (unsigned i = 0; i < FAVORITE_SPEEDS; ++i)
    assert(favorite_nearest(favorite_rpm[i]) == i);
  assert(favorite_nearest(300) == 0 && favorite_nearest(2200) == 14);
  assert(favorite_nearest(-5) == 0 && favorite_nearest(9000) == 14);
  /* Between two speeds: the nearer, the lower on a tie. */
  assert(favorite_nearest(525) == 0 && favorite_nearest(526) == 1);
  assert(favorite_nearest(1225) == 3 && favorite_nearest(1226) == 4);
  assert(favorite_nearest(2065) == 13 && favorite_nearest(2066) == 14);
  /* 10:7 writes: Xiaomi Home's slider at its ends, a point between, a speed of the list. */
  assert(!strcmp(snap("300", 10, 7, true), "390"));
  assert(!strcmp(snap("2200", 10, 7, true), "2150"));
  assert(!strcmp(snap("1000", 10, 7, true), "1200"));
  assert(!strcmp(snap("1600", 10, 7, false), "1600"));
  /* What the MCU refuses stays its to refuse; other properties are not touched. */
  assert(!strcmp(snap("299", 10, 7, false), "299"));
  assert(!strcmp(snap("2201", 10, 7, false), "2201"));
  assert(!strcmp(snap("1000.5", 10, 7, false), "1000.5"));
  assert(!strcmp(snap("\"1000\"", 10, 7, false), "\"1000\""));
  assert(!strcmp(snap("true", 10, 7, false), "true"));
  assert(!strcmp(snap("", 10, 7, false), ""));
  assert(!strcmp(snap("1000", 10, 10, false), "1000"));
  assert(!strcmp(snap("1000", 9, 7, false), "1000"));
  puts("favorite speed tests passed");
  return 0;
}
