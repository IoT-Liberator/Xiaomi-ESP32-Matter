/* decimal_u64/decimal_i64 must spell exactly what the full C library formatter spells. */
#include "decimal64.h"
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static void expect_u64(uint64_t value) {
  char expected[32], actual[DECIMAL64_SIZE + 2];
  int length = snprintf(expected, sizeof expected, "%" PRIu64, value);
  memset(actual, 0x55, sizeof actual);
  assert(decimal_u64(actual, DECIMAL64_SIZE, value) == (size_t)length);
  assert(!strcmp(actual, expected));
  assert(actual[DECIMAL64_SIZE] == 0x55); /* Never writes past the stated capacity. */
  /* Exact fit succeeds; one byte less fails closed with an empty string. */
  memset(actual, 0x55, sizeof actual);
  assert(decimal_u64(actual, (size_t)length + 1, value) == (size_t)length);
  assert(!strcmp(actual, expected) && actual[length + 1] == 0x55);
  memset(actual, 0x55, sizeof actual);
  assert(decimal_u64(actual, (size_t)length, value) == 0);
  assert(actual[0] == 0 && actual[1] == 0x55);
}

static void expect_i64(int64_t value) {
  char expected[32], actual[DECIMAL64_SIZE + 2];
  int length = snprintf(expected, sizeof expected, "%" PRId64, value);
  memset(actual, 0x55, sizeof actual);
  assert(decimal_i64(actual, DECIMAL64_SIZE, value) == (size_t)length);
  assert(!strcmp(actual, expected));
  assert(actual[DECIMAL64_SIZE] == 0x55);
  memset(actual, 0x55, sizeof actual);
  assert(decimal_i64(actual, (size_t)length + 1, value) == (size_t)length);
  assert(!strcmp(actual, expected) && actual[length + 1] == 0x55);
  memset(actual, 0x55, sizeof actual);
  assert(decimal_i64(actual, (size_t)length, value) == 0);
  assert(actual[0] == 0 && actual[1] == 0x55);
}

int main(void) {
  char text[DECIMAL64_SIZE];
  /* The literal spellings, independent of the host formatter. */
  assert(decimal_u64(text, sizeof text, 0) == 1 && !strcmp(text, "0"));
  assert(decimal_u64(text, sizeof text, 1) == 1 && !strcmp(text, "1"));
  assert(decimal_u64(text, sizeof text, 4294967295u) == 10 && !strcmp(text, "4294967295"));
  assert(decimal_u64(text, sizeof text, 4294967296u) == 10 && !strcmp(text, "4294967296"));
  assert(decimal_u64(text, sizeof text, 9007199254740992u) == 16 &&
         !strcmp(text, "9007199254740992"));
  assert(decimal_u64(text, sizeof text, 9223372036854775808u) == 19 &&
         !strcmp(text, "9223372036854775808"));
  assert(decimal_u64(text, sizeof text, UINT64_MAX) == 20 && !strcmp(text, "18446744073709551615"));
  assert(decimal_i64(text, sizeof text, INT64_MAX) == 19 && !strcmp(text, "9223372036854775807"));
  assert(decimal_i64(text, sizeof text, INT64_MIN) == 20 && !strcmp(text, "-9223372036854775808"));
  assert(decimal_i64(text, sizeof text, -1) == 2 && !strcmp(text, "-1"));
  assert(decimal_i64(text, sizeof text, 0) == 1 && !strcmp(text, "0"));

  static const uint64_t anchors[] = {0,
                                     1,
                                     9,
                                     10,
                                     99,
                                     100,
                                     UINT32_MAX,
                                     (uint64_t)1 << 32,
                                     (uint64_t)1 << 53,
                                     (uint64_t)1 << 63,
                                     UINT64_MAX,
                                     999999999999999999u,
                                     1000000000000000000u,
                                     9999999999999999999u,
                                     10000000000000000000u};
  for (size_t i = 0; i < sizeof anchors / sizeof anchors[0]; ++i)
    for (int delta = -2; delta <= 2; ++delta) {
      uint64_t value = anchors[i] + (uint64_t)(int64_t)delta; /* Wraps at both ends on purpose. */
      expect_u64(value);
      expect_i64((int64_t)value);
      expect_i64((int64_t)(0u - value));
    }
  /* Every power of ten and of two, and a fixed pseudo-random sweep over the whole range. */
  for (uint64_t power = 1;; power *= 10) {
    expect_u64(power);
    expect_u64(power - 1);
    if (power == 10000000000000000000u)
      break;
  }
  for (unsigned bit = 0; bit < 64; ++bit) {
    expect_u64((uint64_t)1 << bit);
    expect_i64((int64_t)((uint64_t)1 << bit));
    expect_i64((int64_t)(0u - ((uint64_t)1 << bit)));
  }
  uint64_t state = 0x9e3779b97f4a7c15u;
  for (unsigned i = 0; i < 200000; ++i) {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    uint64_t value = state >> (i % 64);
    expect_u64(value);
    expect_i64((int64_t)value);
    expect_i64((int64_t)state);
  }

  /* Total for degenerate buffers. */
  assert(decimal_u64(NULL, 0, 7) == 0 && decimal_u64(NULL, 21, 7) == 0);
  assert(decimal_i64(NULL, 0, -7) == 0 && decimal_i64(NULL, 21, -7) == 0);
  text[0] = 0x55;
  assert(decimal_u64(text, 0, 7) == 0 && decimal_i64(text, 0, -7) == 0 && text[0] == 0x55);
  assert(decimal_u64(text, 1, 7) == 0 && text[0] == 0);
  text[0] = text[1] = 0x55;
  assert(decimal_i64(text, 1, -7) == 0 && text[0] == 0 && text[1] == 0x55);
  text[0] = text[1] = text[2] = 0x55;
  assert(decimal_i64(text, 2, -7) == 0 && text[0] == 0 && text[2] == 0x55);
  assert(decimal_i64(text, 3, -7) == 2 && !strcmp(text, "-7"));
  puts("decimal64: all spellings match");
  return 0;
}
