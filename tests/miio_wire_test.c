#include "miio_wire.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static const uint8_t golden[] = {
    0x21, 0x31, 0x00, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0xd2, 0x00, 0x00, 0x00, 0x64,
    0x1f, 0x1d, 0x80, 0x25, 0xb9, 0x77, 0xa2, 0xa7, 0xb9, 0x05, 0x1f, 0x78, 0x93, 0xde, 0x18, 0x77,
    0xb8, 0x65, 0x7c, 0x7e, 0x35, 0xad, 0x4b, 0xba, 0x38, 0x8b, 0x5d, 0xf0, 0xfd, 0x39, 0x59, 0x09,
    0x8b, 0x8b, 0xb5, 0xde, 0xc1, 0x83, 0xa5, 0x03, 0xb8, 0x6e, 0x63, 0xc0, 0xe4, 0xfc, 0xe7, 0x97,
    0xbd, 0xef, 0x22, 0x74, 0xd6, 0x8d, 0x0d, 0x42, 0x3c, 0x28, 0xcb, 0xb4, 0x32, 0x86, 0x8c, 0xb0};
int main(void) {
  uint8_t token[16], packet[MIIO_PACKET_MAX], modified[MIIO_PACKET_MAX];
  for (unsigned i = 0; i < 16; ++i)
    token[i] = i;
  char json[MIIO_JSON_MAX + 2], decoded[MIIO_JSON_MAX + 1];
  uint32_t stamp;
  const char *request = "{\"id\":7,\"method\":\"miIO.info\",\"params\":[]}";
  size_t n = miio_encode(token, 1234, 100, request, packet);
  assert(n == sizeof(golden) && !memcmp(packet, golden, n));
  assert(miio_decode(token, 1234, golden, sizeof(golden), &stamp, decoded));
  assert(stamp == 100 && !strcmp(decoded, request));
  for (size_t i = 0; i < n; ++i) {
    memcpy(modified, packet, n);
    modified[i] ^= 1;
    assert(!miio_decode(token, 1234, modified, n, &stamp, decoded));
  }
  token[0] ^= 1;
  assert(!miio_decode(token, 1234, golden, sizeof(golden), &stamp, decoded));
  token[0] ^= 1;
  assert(!miio_decode(token, 1235, golden, sizeof(golden), &stamp, decoded));
  assert(!miio_decode(token, 1234, NULL, 0, &stamp, decoded));
  assert(!miio_decode(token, 1234, packet, MIIO_PACKET_MAX + 1, &stamp, decoded));
  assert(!miio_decode(token, 1234, packet, n - 1, &stamp, decoded));
  assert(!miio_encode(token, 1, 1, "", packet));
  assert(!miio_encode(NULL, 1, 1, "{}", packet));
  memset(json, 'x', MIIO_JSON_MAX + 1);
  json[MIIO_JSON_MAX + 1] = 0;
  assert(!miio_encode(token, 1, 1, json, packet));
  json[MIIO_JSON_MAX] = 0;
  n = miio_encode(token, 1, 1, json, packet);
  assert(n == MIIO_PACKET_MAX);
  assert(miio_decode(token, 1, packet, n, &stamp, decoded));
  assert(!strcmp(json, decoded));
  memset(packet, 255, 32);
  packet[0] = 0x21;
  packet[1] = 0x31;
  packet[2] = 0;
  packet[3] = 32;
  assert(miio_hello(packet, 32));
  assert(!miio_hello(packet, 33));
  packet[10] = 0;
  assert(!miio_hello(packet, 32));
  miio_hello_reply(packet, 1234, 100);
  assert(!miio_hello(packet, 32));
  assert(packet[10] == 4 && packet[11] == 210);
  for (unsigned i = 16; i < 32; ++i)
    assert(packet[i] == 255);
  const uint64_t large_did = UINT64_C(0x12345678aabbccdd);
  n = miio_encode(token, large_did, 77, request, packet);
  assert(n && packet[4] == 0x12 && packet[7] == 0x78 && packet[8] == 0xaa);
  assert(miio_decode(token, large_did, packet, n, &stamp, decoded));
  assert(stamp == 77 && !strcmp(decoded, request));
  assert(!miio_decode(token, (uint32_t)large_did, packet, n, &stamp, decoded));
  packet[4] ^= 1;
  assert(!miio_decode(token, large_did, packet, n, &stamp, decoded));
  puts("MIIO wire codec tests passed");
}
