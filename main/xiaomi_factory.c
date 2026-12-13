#include "xiaomi_factory.h"
uint8_t xiaomi_factory_crc(const uint8_t *data, size_t size) {
  uint8_t crc = 0;
  for (size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (unsigned bit = 0; bit < 8; ++bit)
      crc = (uint8_t)((crc << 1) ^ ((crc & 0x80) ? 0xd5 : 0));
  }
  return crc;
}
bool xiaomi_factory_validate(const uint8_t mac[6], const uint8_t block[24], uint8_t expected,
                             uint64_t *did) {
  if (!mac || !block || !did || (mac[0] & 1))
    return false;
  *did = 0;
  uint8_t bytes[30];
  unsigned mac_set = 0, key_set = 0, key_clear = 0;
  for (unsigned i = 0; i < 6; ++i) {
    bytes[i] = mac[i];
    mac_set |= mac[i];
  }
  uint64_t value = 0;
  for (unsigned i = 0; i < 24; ++i) {
    bytes[6 + i] = block[i];
    if (i < 8)
      value = (value << 8) | block[i];
    else {
      key_set |= block[i];
      key_clear |= block[i] ^ 0xff;
    }
  }
  bool valid = mac_set && value && key_set && key_clear &&
               xiaomi_factory_crc(bytes, sizeof(bytes)) == expected;
  volatile uint8_t *wipe = bytes;
  for (unsigned i = 0; i < sizeof(bytes); ++i)
    wipe[i] = 0;
  if (valid)
    *did = value;
  return valid;
}
