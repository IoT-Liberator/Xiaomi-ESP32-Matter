#pragma once
/* The stock firmware's settings in `minvs`, read for the migration to this firmware
 * (docs/STORAGE_MAP.md, "What `minvs` holds"). Pure parsing: the caller reads the
 * flash, and retires a record. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define STOCK_RECORDS_BYTES 0x4000u

/* Reads `size` bytes at `offset` of the partition; false on an error. */
typedef bool (*stock_records_read_t)(void *context, uint32_t offset, void *data, size_t size);

typedef struct {
  bool model;         /* `ot_config.psm_model` is the model asked for */
  bool token_present; /* `ot_config.psm_token`: 32 hexadecimal characters */
  uint8_t token[16];
  uint64_t account; /* `ot_config.uid`; 0: none, or unbound */
  bool gmt_present; /* `ot_config.gmt_offset`, within 14 hours */
  int32_t gmt_offset;
  char region[3]; /* `ot_config.country_domain`: two lowercase letters, or "" */
  uint8_t ssid_size, password_size;
  uint8_t ssid[32]; /* `network.ssid`, `network.password` */
  uint8_t password[64];
  bool registration_present; /* the first 12 bytes of `ble.config` */
  uint8_t registration[12];
  unsigned records, skipped; /* records seen; records skipped for a bad CRC */
} stock_records_t;

/* Walks the log of `size` bytes and keeps the last live record of each name above, as the stock
 * firmware reads it. A record with a bad CRC or a value of the wrong form is skipped; a header
 * without the magic, or one that would reach past the end, ends the log. False only when a read
 * failed; `out` is then wiped. */
bool stock_records_parse(stock_records_read_t read, void *context, uint32_t size, const char *model,
                         stock_records_t *out);

/* Deletes a value as the stock firmware does: the flag byte of its live records goes from 0xFF to
 * 0xFE, one bit each, and nothing else changes. `retire` does that for the record at `offset`.
 * True when no live record of that name is left. */
typedef int (*stock_records_retire_t)(uint32_t offset);
bool stock_records_forget(stock_records_read_t read, stock_records_retire_t retire, void *context,
                          uint32_t size, const char *name);

/* The raw CRC-32 of the log: reflected, polynomial 0xEDB88320, no initial or final inversion. */
uint32_t stock_records_crc(uint32_t crc, const uint8_t *data, size_t size);

#ifdef __cplusplus
}
#endif
