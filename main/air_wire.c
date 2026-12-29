#include "air_wire.h"
#include <stdio.h>
#include <string.h>

// Never split a scalar. Omit control and directional formatting characters.
size_t air_name(char *out, const char *name, size_t length) {
  size_t used = 0;
  while (name && length) {
    uint8_t lead = (uint8_t)*name;
    unsigned n = lead < 128   ? 1
                 : lead < 194 ? 0
                 : lead < 224 ? 2
                 : lead < 240 ? 3
                 : lead < 245 ? 4
                              : 0;
    if (!n || n > length)
      return 0;
    uint32_t cp = n == 1 ? lead : lead & (127u >> n);
    for (unsigned i = 1; i < n; ++i) {
      if ((name[i] & 192) != 128)
        return 0;
      cp = (cp << 6) | (name[i] & 63);
    }
    if ((n == 3 && cp < 2048) || (n == 4 && cp < 65536) || cp > 0x10ffff ||
        (cp >= 0xd800 && cp <= 0xdfff))
      return 0;
    if (cp >= 32 && !(cp >= 127 && cp <= 159) && !(cp >= 0x200b && cp <= 0x200f) &&
        !(cp >= 0x2028 && cp <= 0x202e) && !(cp >= 0x2060 && cp <= 0x206f) && cp != 0xfeff) {
      if (used + n > AIR_NAME)
        break;
      memcpy(out + used, name, n);
      used += n;
    }
    name += n;
    length -= n;
  }
  return used;
}

void air_put16(air_packet_t *p, uint16_t value) {
  p->bytes[p->size++] = value;
  p->bytes[p->size++] = value >> 8;
}
void air_put32(air_packet_t *p, uint32_t value) {
  air_put16(p, value);
  air_put16(p, value >> 16);
}
void air_command(air_packet_t *p, uint8_t property, uint8_t action, uint16_t argument) {
  p->property = property;
  p->size = 8;
  p->bytes[p->size++] = action;
  if ((property == AIR_CONTROL && (action == AIR_REMOVE || action == AIR_SELECT)) ||
      (property == AIR_DISPLAY && action == 3))
    air_put16(p, argument);
}

bool air_encode(const air_packet_t *p, uint32_t session, uint32_t transaction, char *line,
                size_t capacity) {
  if (capacity < AIR_LINE)
    return false;
  unsigned id = p->property;
  if (!p->size) {
    if (id == AIR_PROBE)
      strcpy(line, "down get_properties 91 50");
    else if (id == AIR_SOURCE || id == AIR_EFFECTIVE || id == AIR_DEMAND || id == AIR_STATUS)
      snprintf(line, capacity, "down air_get 91 %u", id);
    else
      return false;
    return true;
  }
  if (!session || !transaction || p->size <= 8 || p->size > sizeof p->bytes ||
      !(id == AIR_REGISTER || id == AIR_OBSERVE || id == AIR_CONTROL || id == AIR_POLICY ||
        id == AIR_DISPLAY))
    return false;
  air_packet_t prefix = {0};
  air_put32(&prefix, session);
  air_put32(&prefix, transaction);
  int pos = snprintf(line, capacity, "down air_set 91 %u \"", id);
  const char *hex = "0123456789abcdef";
  for (unsigned i = 0; i < p->size; ++i) {
    uint8_t b = i < 8 ? prefix.bytes[i] : p->bytes[i];
    line[pos++] = hex[b >> 4];
    line[pos++] = hex[b & 15];
  }
  line[pos++] = '"';
  line[pos] = 0;
  return true;
}

static uint16_t get16(const uint8_t *b) { return b[0] | b[1] << 8; }
static uint32_t get32(const uint8_t *b) { return get16(b) | (uint32_t)get16(b + 2) << 16; }

static bool decode_page(uint8_t property, const uint8_t *b, size_t n, air_page_t *v) {
  if (n < 8)
    return false;
  v->session = get32(b);
  v->transaction = get32(b + 4);
  b += 8;
  n -= 8;
  switch (property) {
  case AIR_STATUS:
    if (n != 12 || b[0] > 1 || b[1] > 1 || b[2] > AIR_SLOTS || b[3] > AIR_COARSE)
      return false;
    v->open = b[0];
    v->enabled = b[1];
    v->slot = b[2];
    v->channel = b[3];
    v->rejected = get32(b + 4);
    v->error = (int32_t)get32(b + 8);
    return true;
  case AIR_SOURCE:
    if (n < 20 || n > 20 + AIR_NAME || b[0] > AIR_SLOTS || b[1] > AIR_COARSE ||
        air_name(v->name, (const char *)b + 20, n - 20) != n - 20)
      return false;
    v->slot = b[0];
    v->channel = b[1];
    v->id = get16(b + 2);
    v->capabilities = b[4];
    v->state = b[5];
    v->sequence = get16(b + 6);
    v->value = (int32_t)get32(b + 8);
    v->age = get32(b + 12);
    v->remaining = get32(b + 16);
    break;
  case AIR_EFFECTIVE:
    if (n != 8 || (b[0] > AIR_TVOC && b[0] != AIR_COARSE))
      return false;
    v->channel = b[0];
    v->state = b[1];
    v->id = get16(b + 2);
    v->value = (int32_t)get32(b + 4);
    break;
  case AIR_DEMAND:
    if (n != 6)
      return false;
    v->state = b[0];
    v->id = get16(b + 1);
    v->channel = b[3];
    v->rpm = get16(b + 4);
    break;
  default:
    return false;
  }
  if (v->state != AIR_VALID)
    v->value = v->rpm = 0;
  return v->state <= 4;
}

bool air_decode(const char *line, uint8_t property, int *status, air_page_t *page) {
  char prefix[24];
  int len = snprintf(prefix, sizeof prefix, "result 91 %u ", (unsigned)property);
  if (strncmp(line, prefix, len))
    return false;
  const char *s = line + len;
  if (!strncmp(s, "-400", 4) && s[4] >= '1' && s[4] <= '6' && !s[5]) {
    *status = -4000 - (s[4] - '0');
    return true;
  }
  *status = 0;
  if (property == AIR_PROBE)
    return !strcmp(s, "0 \"010818303c3f01\"");
  if (property != AIR_SOURCE && property != AIR_EFFECTIVE && property != AIR_DEMAND &&
      property != AIR_STATUS)
    return !strcmp(s, "0");
  if (strncmp(s, "0 \"", 3))
    return false;
  s += 3;
  size_t size = strlen(s);
  if (size > 121 || !(size & 1) || s[size - 1] != '"')
    return false;
  uint8_t bytes[60] = {0};
  for (size_t i = 0; i < size - 1; ++i) {
    char c = s[i];
    int nibble = c >= '0' && c <= '9'   ? c - '0'
                 : c >= 'a' && c <= 'f' ? c - 'a' + 10
                 : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                        : -1;
    if (nibble < 0)
      return false;
    bytes[i / 2] = bytes[i / 2] * 16 + nibble;
  }
  *page = (air_page_t){0};
  return decode_page(property, bytes, size / 2, page);
}

bool air_read_page(const char *line, uint8_t property, uint32_t session, uint32_t transaction,
                   air_page_t *page) {
  air_page_t reply;
  int status;
  if ((property != AIR_SOURCE && property != AIR_EFFECTIVE && property != AIR_DEMAND &&
       property != AIR_STATUS) ||
      !air_decode(line, property, &status, &reply) || status || reply.session != session ||
      reply.transaction != transaction)
    return false;
  *page = reply;
  return true;
}
