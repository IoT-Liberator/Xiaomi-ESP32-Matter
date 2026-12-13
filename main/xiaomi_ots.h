#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define XIAOMI_OTS_PAYLOAD_MAX 2039u
#define XIAOMI_OTS_RECORD_MAX 2047u
/* Byte stream framing, independent of TLS reads and the device identity provider. */
typedef struct {
  uint16_t id;
  uint8_t type;
  const uint8_t *payload; /* Stream records have an extra NUL sentinel after size bytes. */
  size_t size;
} xiaomi_ots_record_t;
typedef bool (*xiaomi_ots_receive_t)(void *, const xiaomi_ots_record_t *);
typedef struct {
  uint8_t bytes[XIAOMI_OTS_RECORD_MAX + 1];
  size_t used;
  bool failed;
} xiaomi_ots_stream_t;
void xiaomi_ots_stream_reset(xiaomi_ots_stream_t *stream);
bool xiaomi_ots_stream_feed(xiaomi_ots_stream_t *stream, const uint8_t *data, size_t size,
                            xiaomi_ots_receive_t receive, void *context);
size_t xiaomi_ots_encode(uint16_t id, uint8_t type, const void *payload, size_t size,
                         uint8_t *output, size_t capacity);
size_t xiaomi_ots_login(const char *model, uint8_t output[24]);
/* The signer owns its secret. The codec never receives the factory PSK. */
typedef bool (*xiaomi_ots_sign_t)(void *, const uint8_t transcript[64], uint8_t digest[32]);
bool xiaomi_ots_verify_json(uint64_t did, const char *challenge, xiaomi_ots_sign_t sign,
                            void *context, char *output, size_t capacity);
typedef enum { XIAOMI_OTS_REJECTED, XIAOMI_OTS_ACCEPTED, XIAOMI_OTS_CHALLENGE } xiaomi_ots_ack_t;
xiaomi_ots_ack_t xiaomi_ots_login_ack(const uint8_t *data, size_t size, char challenge[33]);
void xiaomi_ots_sync_request(uint64_t milliseconds, uint8_t output[16]);
bool xiaomi_ots_sync_ack(const uint8_t *data, size_t size, uint64_t *milliseconds);
/* Header ID and expected response type are correlated by the session owner. */
bool xiaomi_ots_ack_matches(const xiaomi_ots_record_t *record, uint16_t id, uint8_t type);
#ifdef __cplusplus
}
#endif
