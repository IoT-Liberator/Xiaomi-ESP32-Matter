#pragma once
#include "air_bridge.h"
enum { AIR_NAME = 24, AIR_LINE = 128 };
// Derived coarse index on readback pages only. It has no source mask bit.
enum { AIR_COARSE = 6 };
enum {
  AIR_PROBE = 50,
  AIR_REGISTER,
  AIR_OBSERVE,
  AIR_CONTROL,
  AIR_SOURCE,
  AIR_EFFECTIVE,
  AIR_DEMAND,
  AIR_POLICY,
  AIR_STATUS,
  AIR_DISPLAY
};
enum { AIR_OPEN, AIR_REMOVE, AIR_CLEAR, AIR_SELECT, AIR_CLOSE };
typedef struct {
  uint8_t property, size;
  uint8_t bytes[48];
} air_packet_t;
typedef struct {
  uint32_t session, transaction;
  uint8_t slot, channel, capabilities, state;
  uint16_t id, sequence, rpm;
  int32_t value, error;
  uint32_t age, remaining, rejected;
  bool open, enabled;
  char name[AIR_NAME + 1];
} air_page_t;
void air_put16(air_packet_t *p, uint16_t value);
void air_put32(air_packet_t *p, uint32_t value);
void air_command(air_packet_t *p, uint8_t property, uint8_t action, uint16_t argument);
bool air_encode(const air_packet_t *p, uint32_t session, uint32_t transaction, char *line,
                size_t capacity);
bool air_decode(const char *line, uint8_t property, int *status, air_page_t *page);
size_t air_name(char *out, const char *name, size_t length);

// A private observer must retain the selection's commit, never a cached page.
bool air_read_page(const char *line, uint8_t property, uint32_t session, uint32_t transaction,
                   air_page_t *page);
