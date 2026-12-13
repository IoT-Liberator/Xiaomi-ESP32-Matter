#pragma once

#include <stddef.h>
#include <stdint.h>

/* Decimal spelling of 64-bit integers without printf.
 *
 * The firmware links the size-reduced C library formatter, which accepts only the h, l and L
 * length modifiers: a conversion with the ll modifier is not an error there, it prints wrong text.
 * Device and user identifiers and POSIX time are 64-bit and go onto the UART, LAN and cloud
 * wires, so they are spelled here instead. tools/check-printf-formats.py rejects the
 * unsupported conversions in firmware sources. */

/* Longest spelling, "-9223372036854775808" or "18446744073709551615", and its terminator. */
#define DECIMAL64_SIZE 21

static inline size_t decimal64_spell(char *out, size_t capacity, uint64_t magnitude, int negative) {
  char reversed[DECIMAL64_SIZE - 1];
  size_t count = 0;
  do {
    reversed[count++] = (char)('0' + magnitude % 10u);
    magnitude /= 10u;
  } while (magnitude);
  if (negative)
    reversed[count++] = '-';
  if (!out || capacity <= count) {
    if (out && capacity)
      out[0] = 0;
    return 0;
  }
  for (size_t i = 0; i < count; ++i)
    out[i] = reversed[count - 1 - i];
  out[count] = 0;
  return count;
}

/* Both functions write the spelling and a terminator and return the spelling's length. When it
 * does not fit they return 0 and leave an empty string (nothing at all for no buffer). */
static inline size_t decimal_u64(char *out, size_t capacity, uint64_t value) {
  return decimal64_spell(out, capacity, value, 0);
}

static inline size_t decimal_i64(char *out, size_t capacity, int64_t value) {
  /* Negation in unsigned arithmetic is defined for INT64_MIN as well. */
  return value < 0 ? decimal64_spell(out, capacity, 0u - (uint64_t)value, 1)
                   : decimal64_spell(out, capacity, (uint64_t)value, 0);
}
