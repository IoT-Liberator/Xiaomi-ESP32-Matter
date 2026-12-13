#include "onboarding_payload.h"
#include <stddef.h>

bool onboarding_passcode_valid(uint32_t passcode) {
  if (passcode == 0 || passcode > ONBOARDING_PASSCODE_MAX)
    return false;
  if (passcode == 12345678u || passcode == 87654321u)
    return false;
  return passcode % 11111111u != 0;
}

static bool fields_valid(const onboarding_fields_t *fields) {
  return fields && fields->flow <= 2 && fields->discriminator <= ONBOARDING_DISCRIMINATOR_MAX &&
         onboarding_passcode_valid(fields->passcode);
}

/* Fields are packed from the least significant bit of the first byte upwards. */
static void put_bits(uint8_t *bytes, unsigned *position, uint32_t value, unsigned width) {
  for (unsigned bit = 0; bit < width; ++bit, ++*position)
    if (value >> bit & 1u)
      bytes[*position / 8] |= (uint8_t)(1u << (*position % 8));
}

bool onboarding_qr(const onboarding_fields_t *fields, char out[ONBOARDING_QR_SIZE]) {
  static const char alphabet[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ-.";
  if (!out)
    return false;
  out[0] = '\0';
  if (!fields_valid(fields))
    return false;
  uint8_t packed[11] = {0};
  unsigned position = 0;
  put_bits(packed, &position, 0, 3); /* version */
  put_bits(packed, &position, fields->vendor_id, 16);
  put_bits(packed, &position, fields->product_id, 16);
  put_bits(packed, &position, fields->flow, 2);
  put_bits(packed, &position, fields->discovery, 8);
  put_bits(packed, &position, fields->discriminator, 12);
  put_bits(packed, &position, fields->passcode, 27);
  /* Four padding bits remain zero: 88 bits in all. */
  char *cursor = out;
  *cursor++ = 'M';
  *cursor++ = 'T';
  *cursor++ = ':';
  /* Three bytes become five characters, the last two bytes four; least significant first. */
  for (size_t offset = 0; offset < sizeof(packed); offset += 3) {
    size_t count = sizeof(packed) - offset >= 3 ? 3 : sizeof(packed) - offset;
    uint32_t value = 0;
    for (size_t i = 0; i < count; ++i)
      value |= (uint32_t)packed[offset + i] << (8 * i);
    for (unsigned i = 0; i < (count == 3 ? 5u : 4u); ++i, value /= 38)
      *cursor++ = alphabet[value % 38];
  }
  *cursor = '\0';
  return true;
}

char onboarding_check_digit(const char *digits) {
  /* The dihedral group D5 and the permutation of Verhoeff's scheme. */
  static const uint8_t multiply[10][10] = {
      {0, 1, 2, 3, 4, 5, 6, 7, 8, 9}, {1, 2, 3, 4, 0, 6, 7, 8, 9, 5},
      {2, 3, 4, 0, 1, 7, 8, 9, 5, 6}, {3, 4, 0, 1, 2, 8, 9, 5, 6, 7},
      {4, 0, 1, 2, 3, 9, 5, 6, 7, 8}, {5, 9, 8, 7, 6, 0, 4, 3, 2, 1},
      {6, 5, 9, 8, 7, 1, 0, 4, 3, 2}, {7, 6, 5, 9, 8, 2, 1, 0, 4, 3},
      {8, 7, 6, 5, 9, 3, 2, 1, 0, 4}, {9, 8, 7, 6, 5, 4, 3, 2, 1, 0}};
  static const uint8_t permutation[10] = {1, 5, 7, 6, 2, 8, 3, 0, 9, 4};
  if (!digits)
    return 0;
  size_t length = 0;
  while (digits[length])
    ++length;
  unsigned check = 0;
  for (size_t i = 1; i <= length; ++i) {
    char character = digits[length - i];
    if (character < '0' || character > '9')
      return 0;
    unsigned value = (unsigned)(character - '0');
    /* The digit at distance i from the end is permuted i times; the permutation has order 8. */
    for (size_t round = 0; round < i % 8; ++round)
      value = permutation[value];
    check = multiply[check][value];
  }
  /* Inverse in D5: rotations 1 to 4 pair up, every other element is its own inverse. */
  if (check > 0 && check < 5)
    check = 5 - check;
  return (char)('0' + check);
}

static char *put_decimal(char *cursor, uint32_t value, unsigned digits) {
  for (unsigned i = digits; i-- > 0; value /= 10)
    cursor[i] = (char)('0' + value % 10);
  return cursor + digits;
}

bool onboarding_manual(const onboarding_fields_t *fields, char out[ONBOARDING_MANUAL_SIZE]) {
  if (!out)
    return false;
  out[0] = '\0';
  if (!fields_valid(fields))
    return false;
  bool with_ids = fields->flow != 0;
  uint32_t short_discriminator = fields->discriminator >> 8;
  char *cursor = out;
  cursor = put_decimal(cursor, short_discriminator >> 2 | (with_ids ? 4u : 0u), 1);
  cursor = put_decimal(cursor, (short_discriminator & 3u) << 14 | (fields->passcode & 0x3FFFu), 5);
  cursor = put_decimal(cursor, fields->passcode >> 14, 4);
  if (with_ids) {
    cursor = put_decimal(cursor, fields->vendor_id, 5);
    cursor = put_decimal(cursor, fields->product_id, 5);
  }
  *cursor = '\0';
  *cursor++ = onboarding_check_digit(out);
  *cursor = '\0';
  return true;
}
