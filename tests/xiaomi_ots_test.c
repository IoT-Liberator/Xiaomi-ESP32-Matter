#include "xiaomi_factory.h"
#include "xiaomi_ots.h"
#include <assert.h>
#include <openssl/hmac.h>
#include <stdio.h>
#include <string.h>

static unsigned received;
static bool receive(void *ctx, const xiaomi_ots_record_t *r) {
  (void)ctx;
  assert(r->id == 0x1234 && r->type == 6 && r->size == 3);
  assert(!memcmp(r->payload, "abc", 3) && r->payload[3] == 0);
  ++received;
  return true;
}
static bool reject(void *ctx, const xiaomi_ots_record_t *r) {
  (void)ctx;
  (void)r;
  return false;
}
static bool sign(void *ctx, const uint8_t data[64], uint8_t digest[32]) {
  assert(!memcmp(data, (uint8_t[32]){0}, 32));
  assert(!memcmp(data + 32, "0123456789abcdef0123456789abcdef", 32));
  const uint8_t key[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  unsigned n;
  if (ctx)
    return false;
  return HMAC(EVP_sha256(), key, 16, data, 64, digest, &n) && n == 32;
}
static xiaomi_ots_ack_t ack(const char *json) {
  char challenge[33];
  return xiaomi_ots_login_ack((const uint8_t *)json, strlen(json), challenge);
}
int main(void) {
  uint8_t frame[2048];
  const uint8_t expected[] = {1, 0x12, 0x34, 0, 0, 6, 0, 3, 'a', 'b', 'c'};
  assert(xiaomi_ots_encode(0x1234, 6, "abc", 3, frame, sizeof(frame)) == sizeof(expected));
  assert(!memcmp(frame, expected, sizeof(expected)));
  for (size_t split = 0; split <= sizeof(expected); ++split) {
    xiaomi_ots_stream_t stream;
    xiaomi_ots_stream_reset(&stream);
    assert(xiaomi_ots_stream_feed(&stream, expected, split, receive, NULL));
    assert(
        xiaomi_ots_stream_feed(&stream, expected + split, sizeof(expected) - split, receive, NULL));
  }
  assert(received == sizeof(expected) + 1);
  xiaomi_ots_stream_t stream;
  xiaomi_ots_stream_reset(&stream);
  memcpy(frame, expected, sizeof(expected));
  memcpy(frame + sizeof(expected), expected, sizeof(expected));
  assert(xiaomi_ots_stream_feed(&stream, frame, 2 * sizeof(expected), receive, NULL));
  for (size_t i = 0; i < sizeof(expected); ++i)
    assert(xiaomi_ots_stream_feed(&stream, expected + i, 1, receive, NULL));
  for (unsigned bad = 0; bad < 5; ++bad) {
    memcpy(frame, expected, sizeof(expected));
    if (bad == 0)
      frame[0] = 2;
    if (bad == 1)
      frame[3] = 1;
    if (bad == 2)
      frame[4] = 1;
    if (bad == 3)
      frame[5] = 8;
    if (bad == 4) {
      frame[6] = 8;
      frame[7] = 0;
    }
    xiaomi_ots_stream_reset(&stream);
    assert(!xiaomi_ots_stream_feed(&stream, frame, sizeof(expected), receive, NULL));
    assert(!xiaomi_ots_stream_feed(&stream, expected, sizeof(expected), receive, NULL));
  }
  xiaomi_ots_stream_reset(&stream);
  assert(!xiaomi_ots_stream_feed(&stream, expected, sizeof(expected), reject, NULL));
  assert(!xiaomi_ots_stream_feed(NULL, expected, 1, receive, NULL));
  xiaomi_ots_stream_reset(&stream);
  assert(!xiaomi_ots_stream_feed(&stream, NULL, 1, receive, NULL));
  assert(!xiaomi_ots_stream_feed(&stream, frame, 1, NULL, NULL));
  assert(!xiaomi_ots_encode(1, 8, NULL, 0, frame, sizeof(frame)));
  assert(!xiaomi_ots_encode(1, 1, NULL, 1, frame, sizeof(frame)));
  assert(!xiaomi_ots_encode(1, 1, frame, 2040, frame, sizeof(frame)));
  assert(!xiaomi_ots_encode(1, 1, "x", 1, frame, 8));
  assert(!xiaomi_ots_encode(1, 1, "x", 1, NULL, 10));
  assert(xiaomi_ots_encode(1, 2, NULL, 0, frame, sizeof(frame)) == 8);
  assert(xiaomi_ots_login("zhimi.airpurifier.mb3", frame) == 22);
  assert(frame[0] == 21 && !memcmp(frame + 1, "zhimi.airpurifier.mb3", 21));
  assert(!xiaomi_ots_login("", frame));
  assert(!xiaomi_ots_login("123456789012345678901234", frame));
  assert(!xiaomi_ots_login("bad\n", frame));
  assert(!xiaomi_ots_login(NULL, frame));
  char output[128];
  assert(xiaomi_ots_verify_json(UINT64_MAX, "0123456789abcdef0123456789abcdef", sign, NULL, output,
                                sizeof(output)));
  assert(strstr(output, "\"did\":18446744073709551615,"));
  assert(strstr(output, "LyhItd6jlV4OBTpKzvkH1fShAozxTZgjlEitiTBwu14="));
  assert(strstr(output, "\"sign\":\"") && strlen(strstr(output, "\"sign\":\"") + 8) == 46);
  assert(!xiaomi_ots_verify_json(1, "0123456789abcdef0123456789abcdef", sign, NULL, output, 4));
  assert(output[0] == 0);
  assert(!xiaomi_ots_verify_json(1, "0123456789abcdef0123456789abcdef", sign, (void *)1, output,
                                 sizeof(output)));
  assert(!xiaomi_ots_verify_json(0, "a", sign, NULL, output, sizeof(output)));
  assert(!xiaomi_ots_verify_json(1, "", sign, NULL, output, sizeof(output)));
  assert(!xiaomi_ots_verify_json(1, "a\n", sign, NULL, output, sizeof(output)));
  assert(!xiaomi_ots_verify_json(1, "12345678901234567890123456789012345", sign, NULL, output,
                                 sizeof(output)));
  assert(!xiaomi_ots_verify_json(1, NULL, sign, NULL, output, sizeof(output)));
  assert(ack("{\"code\":0}") == XIAOMI_OTS_ACCEPTED);
  assert(ack("{\"code\":1,\"sign_suite\":1,\"cloud_random\":\"abc\"}") == XIAOMI_OTS_CHALLENGE);
  const char *bad_json[] = {
      "[]",
      "null",
      "{}",
      "{\"code\":2}",
      "{\"code\":0,\"code\":1}",
      "{\"code\":1,\"sign_suite\":2,\"cloud_random\":\"abc\"}",
      "{\"code\":1,\"sign_suite\":1}",
      "{\"code\":\"0\"}",
      "{\"code\":0}junk",
      "{\"code\":0,\"x\":{}}",
      "{\"code\":0,\"x\":[]}",
      "{\"code\":1,\"sign_suite\":1,\"cloud_random\":\"a\\u0000b\"}",
      "{\"code\":",
      "}",
      "{\"code\":0,\"a\":1,\"b\":1,\"c\":1,\"d\":1,\"e\":1,\"f\":1,\"g\":1,\"h\":1}"};
  for (size_t i = 0; i < sizeof(bad_json) / sizeof(*bad_json); ++i)
    assert(ack(bad_json[i]) == XIAOMI_OTS_REJECTED);
  char challenge[33];
  assert(xiaomi_ots_login_ack((uint8_t[]){0}, 1, challenge) == XIAOMI_OTS_ACCEPTED);
  assert(xiaomi_ots_login_ack((uint8_t[]){0, 0}, 2, challenge) == XIAOMI_OTS_REJECTED);
  assert(xiaomi_ots_login_ack(NULL, 1, challenge) == XIAOMI_OTS_REJECTED);
  assert(xiaomi_ots_login_ack(frame, 257, challenge) == XIAOMI_OTS_REJECTED);
  xiaomi_ots_sync_request(UINT64_C(0x0102030405060708), frame);
  assert(!memcmp(frame, (uint8_t[]){1, 2, 3, 4, 5, 6, 7, 8, 0, 0, 0, 0, 0, 0, 0, 0}, 16));
  memcpy(frame + 8, frame, 8);
  uint64_t value;
  assert(xiaomi_ots_sync_ack(frame, 16, &value) && value == UINT64_C(0x0102030405060708));
  assert(!xiaomi_ots_sync_ack(frame, 15, &value));
  assert(!xiaomi_ots_sync_ack(NULL, 16, &value));
  xiaomi_ots_record_t record = {42, 3, NULL, 0};
  assert(xiaomi_ots_ack_matches(&record, 42, 3));
  assert(!xiaomi_ots_ack_matches(&record, 43, 3));
  assert(!xiaomi_ots_ack_matches(NULL, 42, 3));
  assert(xiaomi_factory_crc((const uint8_t *)"123456789", 9) == 0xbc);
  uint8_t identity[30] = {0x02, 1, 2, 3, 4, 5, 0x12, 0x34, 0x56, 0x78, 0x9a, 0xbc, 0xde, 0xf0};
  for (unsigned i = 14; i < 30; ++i)
    identity[i] = (uint8_t)i;
  uint8_t crc = xiaomi_factory_crc(identity, 30);
  assert(xiaomi_factory_validate(identity, identity + 6, crc, &value) &&
         value == UINT64_C(0x123456789abcdef0));
  for (unsigned i = 0; i < 240; ++i) {
    identity[i / 8] ^= (uint8_t)(1u << (i % 8));
    assert(!xiaomi_factory_validate(identity, identity + 6, crc, &value));
    identity[i / 8] ^= (uint8_t)(1u << (i % 8));
  }
  memset(identity + 14, 0, 16);
  assert(
      !xiaomi_factory_validate(identity, identity + 6, xiaomi_factory_crc(identity, 30), &value));
  memset(identity + 14, 255, 16);
  assert(
      !xiaomi_factory_validate(identity, identity + 6, xiaomi_factory_crc(identity, 30), &value));
  assert(!xiaomi_factory_validate(NULL, identity, 0, &value));
  puts("OTS codec and factory fixtures passed");
}
