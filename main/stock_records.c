#include "stock_records.h"
#include <string.h>

enum { HEADER = 16, CHUNK = 64, LIVE = 0xFF };

uint32_t stock_records_crc(uint32_t crc, const uint8_t *data, size_t size) {
  while (size--) {
    crc ^= *data++;
    for (int bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return crc;
}

static void wipe(void *memory, size_t size) {
  volatile uint8_t *p = (volatile uint8_t *)memory;
  while (size--)
    *p++ = 0;
}

static int hex(uint8_t c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  c |= 0x20;
  return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* A decimal number of at most `digits` digits after an optional minus sign. */
static bool decimal(const uint8_t *text, size_t size, bool sign, uint64_t *value, bool *negative) {
  *value = 0;
  *negative = sign && size && text[0] == '-';
  size_t i = *negative;
  if (i == size || size - i > 19)
    return false;
  for (; i < size; ++i) {
    if (text[i] < '0' || text[i] > '9')
      return false;
    *value = *value * 10 + (text[i] - '0');
  }
  return true;
}

static bool named(const char *name, size_t size, const char *expected) {
  return strlen(expected) == size && !memcmp(name, expected, size);
}

/* One live record with a good CRC, its value (the first CHUNK bytes) in `value`. */
static void take(stock_records_t *out, const char *name, size_t name_size, const uint8_t *value,
                 size_t size, const char *model) {
  uint64_t number;
  bool negative;
  if (named(name, name_size, "ot_config.psm_model")) {
    out->model = model && strlen(model) == size && !memcmp(value, model, size);
  } else if (named(name, name_size, "ot_config.psm_token")) {
    bool good = size == 32;
    for (size_t i = 0; good && i < 16; ++i) {
      int high = hex(value[2 * i]), low = hex(value[2 * i + 1]);
      good = high >= 0 && low >= 0;
      out->token[i] = (uint8_t)(good ? high << 4 | low : 0);
    }
    out->token_present = good;
    if (!good)
      wipe(out->token, sizeof(out->token));
  } else if (named(name, name_size, "ot_config.uid")) {
    out->account = !size ? 0 : decimal(value, size, false, &number, &negative) ? number : 0;
  } else if (named(name, name_size, "ot_config.gmt_offset")) {
    out->gmt_present = decimal(value, size, true, &number, &negative) && number <= 14 * 3600;
    out->gmt_offset = out->gmt_present ? (negative ? -(int32_t)number : (int32_t)number) : 0;
  } else if (named(name, name_size, "ot_config.country_domain")) {
    bool good =
        size == 2 && value[0] >= 'a' && value[0] <= 'z' && value[1] >= 'a' && value[1] <= 'z';
    out->region[0] = good ? (char)value[0] : 0;
    out->region[1] = good ? (char)value[1] : 0;
    out->region[2] = 0;
  } else if (named(name, name_size, "network.ssid")) {
    out->ssid_size = (uint8_t)(size <= sizeof(out->ssid) ? size : 0);
    wipe(out->ssid, sizeof(out->ssid));
    memcpy(out->ssid, value, out->ssid_size);
  } else if (named(name, name_size, "network.password")) {
    out->password_size = (uint8_t)(size <= sizeof(out->password) ? size : 0);
    wipe(out->password, sizeof(out->password));
    memcpy(out->password, value, out->password_size);
  } else if (named(name, name_size, "ble.config")) {
    out->registration_present = size == 44;
    memcpy(out->registration, value, sizeof(out->registration));
    if (!out->registration_present)
      wipe(out->registration, sizeof(out->registration));
  }
}

bool stock_records_parse(stock_records_read_t read, void *context, uint32_t size, const char *model,
                         stock_records_t *out) {
  memset(out, 0, sizeof(*out));
  uint8_t header[HEADER], value[CHUNK], chunk[CHUNK];
  char name[CHUNK];
  bool ok = true;
  for (uint32_t offset = 0; ok && size - offset >= HEADER;) {
    if (!(ok = read(context, offset, header, HEADER)))
      break;
    static const uint8_t erased[4] = {0xFF, 0xFF, 0xFF, 0xFF};
    if (!memcmp(header, erased, 4) || header[0] != 0x55 || header[1] != 0xAA)
      break;
    uint32_t stored = header[4] | header[5] << 8 | header[6] << 16 | (uint32_t)header[7] << 24;
    size_t length = header[8] | header[9] << 8, name_size = header[12];
    if (!name_size || name_size > sizeof(name) || name_size > size - offset - HEADER ||
        length > size - offset - HEADER - name_size)
      break;
    ++out->records;
    if (!(ok = read(context, offset + HEADER, name, name_size)))
      break;
    uint32_t crc = stock_records_crc(0, (const uint8_t *)name, name_size);
    for (size_t done = 0; ok && done < length;) {
      size_t part = length - done < CHUNK ? length - done : CHUNK;
      ok = read(context, offset + HEADER + name_size + done, done ? chunk : value, part);
      crc = stock_records_crc(crc, done ? chunk : value, part);
      done += part;
    }
    if (!ok)
      break;
    uint8_t flags = header[2];
    header[2] = LIVE;
    memset(header + 4, 0xFF, 4);
    crc = stock_records_crc(crc, header, HEADER);
    if (crc != stored)
      ++out->skipped;
    else if (flags == LIVE)
      take(out, name, name_size, value, length, model);
    offset += HEADER + name_size + length;
  }
  wipe(value, sizeof(value));
  wipe(chunk, sizeof(chunk));
  if (!ok)
    wipe(out, sizeof(*out));
  return ok;
}

bool stock_records_forget(stock_records_read_t read, stock_records_retire_t retire, void *context,
                          uint32_t size, const char *wanted) {
  uint8_t header[HEADER];
  char name[CHUNK];
  for (uint32_t offset = 0; size - offset >= HEADER;) {
    if (!read(context, offset, header, HEADER))
      return false;
    size_t length = header[8] | header[9] << 8, name_size = header[12];
    if (header[0] != 0x55 || header[1] != 0xAA || !name_size || name_size > sizeof(name) ||
        name_size > size - offset - HEADER || length > size - offset - HEADER - name_size)
      return true; /* the end of the log */
    if (!read(context, offset + HEADER, name, name_size))
      return false;
    if (header[2] == LIVE && named(name, name_size, wanted) && retire(offset) != 0)
      return false;
    offset += HEADER + (uint32_t)(name_size + length);
  }
  return true;
}
