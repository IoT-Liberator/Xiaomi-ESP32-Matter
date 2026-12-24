/* The reader of the stock firmware's `minvs` log (main/stock_records.h), on synthetic logs only:
 * every value here is made up. */
#include "stock_records.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t flash[STOCK_RECORDS_BYTES];
static size_t used;
static int fail_at = -1, reads;

static bool read_flash(void *context, uint32_t offset, void *data, size_t size) {
  (void)context;
  if (reads++ == fail_at)
    return false;
  assert(offset + size <= sizeof(flash));
  memcpy(data, flash + offset, size);
  return true;
}

static void erase(void) {
  memset(flash, 0xFF, sizeof(flash));
  used = 0;
}

/* Appends a record as the stock firmware writes it; returns its offset. */
static size_t record(const char *name, const void *value, size_t length, uint8_t flags,
                     uint16_t object) {
  size_t at = used, name_size = strlen(name);
  uint8_t *h = flash + at;
  h[0] = 0x55, h[1] = 0xAA, h[2] = 0xFF, h[3] = 0xFF;
  memset(h + 4, 0xFF, 4);
  h[8] = (uint8_t)length, h[9] = (uint8_t)(length >> 8);
  h[10] = (uint8_t)object, h[11] = (uint8_t)(object >> 8);
  h[12] = (uint8_t)name_size;
  memset(h + 13, 0xFF, 3);
  memcpy(h + 16, name, name_size);
  memcpy(h + 16 + name_size, value, length);
  uint32_t crc = stock_records_crc(0, h + 16, name_size + length);
  crc = stock_records_crc(crc, h, 16);
  h[4] = (uint8_t)crc, h[5] = (uint8_t)(crc >> 8), h[6] = (uint8_t)(crc >> 16),
  h[7] = (uint8_t)(crc >> 24);
  h[2] = flags;
  used += 16 + name_size + length;
  return at;
}
static size_t text(const char *name, const char *value, uint8_t flags) {
  return record(name, value, strlen(value), flags, 1);
}

static const char *Model = "zhimi.airpurifier.mb3";
static stock_records_t parse(void) {
  stock_records_t r;
  reads = 0;
  assert(stock_records_parse(read_flash, NULL, sizeof(flash), Model, &r));
  return r;
}

static void bound_unit(void) {
  erase();
  /* An older token and network, superseded; the live ones come later. */
  text("ot_config.psm_token", "00000000000000000000000000000000", 0xFE);
  text("ot_config.psm_model", Model, 0xFF);
  text("network.ssid", "old-net", 0xFE);
  text("network.password", "old-password", 0xFE);
  uint8_t ble[44];
  for (int i = 0; i < 44; ++i)
    ble[i] = (uint8_t)(i + 1);
  record("ble.config", ble, sizeof(ble), 0xFF, 6);
  text("ble.event_rule", "", 0xFF);
  uint8_t rule[200];
  memset(rule, 'r', sizeof(rule)); /* a value longer than any kept: streamed through the CRC */
  record("ble.event_rule", rule, sizeof(rule), 0xFF, 9);
  text("ot_config.psm_token", "0123456789abcdefFEDCBA9876543210", 0xFF);
  text("ot_config.uid", "1234567890", 0xFF);
  text("ot_config.gmt_offset", "-18000", 0xFF);
  text("ot_config.country_domain", "de", 0xFF);
  text("network.wifi_country", "RO", 0xFF);
  text("network.ssid", "synthetic-net", 0xFF);
  text("network.password", "synthetic-pass", 0xFF);
  stock_records_t r = parse();
  assert(r.model && r.records == 14 && !r.skipped);
  static const uint8_t token[16] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef,
                                    0xfe, 0xdc, 0xba, 0x98, 0x76, 0x54, 0x32, 0x10};
  assert(r.token_present && !memcmp(r.token, token, 16));
  assert(r.account == 1234567890 && r.gmt_present && r.gmt_offset == -18000);
  assert(!strcmp(r.region, "de"));
  assert(r.ssid_size == 13 && !memcmp(r.ssid, "synthetic-net", 13));
  assert(r.password_size == 14 && !memcmp(r.password, "synthetic-pass", 14));
  assert(r.registration_present && r.registration[0] == 1 && r.registration[11] == 12);
  /* Another model: read, and said so. */
  reads = 0;
  assert(stock_records_parse(read_flash, NULL, sizeof(flash), "zhimi.airpurifier.ma4", &r));
  assert(!r.model && r.token_present);
}

static void unbound_and_restored(void) {
  /* The stock reset: network and account deleted (flags cleared in place), the uid empty. */
  erase();
  text("ot_config.psm_model", Model, 0xFF);
  text("ot_config.psm_token", "0123456789abcdef0123456789abcdef", 0xFF);
  text("network.ssid", "synthetic-net", 0xFE);
  text("network.password", "synthetic-pass", 0xFE);
  text("ot_config.uid", "1234567890", 0xFE);
  text("ot_config.uid", "", 0xFF);
  text("ot_config.country_domain", "", 0xFF);
  stock_records_t r = parse();
  assert(r.model && r.token_present && !r.account && !r.ssid_size && !r.password_size);
  assert(!r.region[0] && !r.registration_present && !r.gmt_present);
}

static void damaged(void) {
  /* A bad CRC skips that record only. */
  erase();
  text("ot_config.psm_model", Model, 0xFF);
  size_t token = text("ot_config.psm_token", "0123456789abcdef0123456789abcdef", 0xFF);
  text("ot_config.uid", "42", 0xFF);
  flash[token + 20] ^= 1;
  stock_records_t r = parse();
  assert(r.records == 3 && r.skipped == 1 && !r.token_present && r.account == 42);
  /* Values of the wrong form are not taken. */
  erase();
  text("ot_config.psm_token", "0123456789abcdef0123456789abcdeg", 0xFF);
  text("ot_config.uid", "12x", 0xFF);
  text("ot_config.gmt_offset", "50401", 0xFF);
  text("ot_config.country_domain", "DE", 0xFF);
  text("network.ssid", "123456789012345678901234567890123", 0xFF);
  record("ble.config", "short", 5, 0xFF, 6);
  text("ot_config.psm_model", "zhimi.airpurifier.mb", 0xFF);
  r = parse();
  assert(r.records == 7 && !r.skipped);
  assert(!r.token_present && !r.account && !r.gmt_present && !r.region[0] && !r.ssid_size);
  assert(!r.registration_present && !r.model);
  /* A header without the magic ends the log, and so does one that reaches past the end. */
  erase();
  text("ot_config.uid", "7", 0xFF);
  size_t second = text("ot_config.uid", "8", 0xFF);
  flash[second + 1] = 0x78;
  text("ot_config.uid", "9", 0xFF);
  r = parse();
  assert(r.records == 1 && r.account == 7);
  erase();
  text("ot_config.uid", "7", 0xFF);
  size_t last = used;
  flash[last] = 0x55, flash[last + 1] = 0xAA, flash[last + 8] = 0xFF, flash[last + 9] = 0xFF;
  flash[last + 12] = 4;
  r = parse();
  assert(r.records == 1 && r.account == 7);
  /* A name too long, or none: the end. */
  flash[last + 8] = 1, flash[last + 9] = 0, flash[last + 12] = 0;
  r = parse();
  assert(r.records == 1);
  /* A record that ends exactly at the end of the partition is read; a header that does not fit
   * is not. */
  erase();
  size_t room = sizeof(flash) - 16 - strlen("ot_config.uid");
  uint8_t big[STOCK_RECORDS_BYTES];
  memset(big, '1', sizeof(big));
  record("ot_config.uid", big, room, 0xFF, 7);
  r = parse();
  assert(r.records == 1 && !r.account); /* too many digits for an account */
  /* An erased partition holds nothing. */
  erase();
  r = parse();
  assert(!r.records && !r.token_present && !r.model);
  /* A failed read wipes everything found so far. */
  erase();
  text("ot_config.psm_token", "0123456789abcdef0123456789abcdef", 0xFF);
  text("ot_config.uid", "42", 0xFF);
  for (int at = 0; at < 6; ++at) {
    fail_at = at;
    reads = 0;
    assert(!stock_records_parse(read_flash, NULL, sizeof(flash), Model, &r));
    assert(!r.token_present && !r.account);
  }
  fail_at = -1;
}

static int retire_fails, retired;
static int retire(uint32_t offset) {
  if (retire_fails)
    return -1;
  assert(flash[offset] == 0x55 && flash[offset + 2] == 0xFF);
  flash[offset + 2] = 0xFE;
  ++retired;
  return 0;
}
/* Deleting a value as the stock firmware does. */
static void forgotten(void) {
  bound_unit();
  text("ot_config.uid", "77", 0xFF); /* a power cut between the new record and the old one's flag */
  text("ot_config.uid", "88", 0xFE);
  text("ot_config.uid2", "99", 0xFF);
  uint8_t before[sizeof(flash)];
  memcpy(before, flash, sizeof(flash));
  assert(parse().account == 77);
  retire_fails = 1;
  assert(!stock_records_forget(read_flash, retire, NULL, sizeof(flash), "ot_config.uid"));
  assert(!memcmp(before, flash, sizeof(flash)));
  retire_fails = 0;
  assert(stock_records_forget(read_flash, retire, NULL, sizeof(flash), "ot_config.uid"));
  assert(retired == 2);
  unsigned changed = 0;
  for (size_t i = 0; i < sizeof(flash); ++i)
    changed += before[i] != flash[i];
  stock_records_t r = parse();
  assert(changed == 2 && !r.account && r.token_present && r.model && !r.skipped);
  /* Again, and on an empty log: nothing to do. A failed read is not "nothing left". */
  assert(stock_records_forget(read_flash, retire, NULL, sizeof(flash), "ot_config.uid"));
  assert(retired == 2);
  reads = 0, fail_at = 3;
  assert(!stock_records_forget(read_flash, retire, NULL, sizeof(flash), "ot_config.uid"));
  fail_at = -1;
  erase();
  assert(stock_records_forget(read_flash, retire, NULL, sizeof(flash), "ot_config.uid"));
}

int main(void) {
  bound_unit();
  unbound_and_restored();
  damaged();
  forgotten();
  puts("stock records: last live record per name, CRC, form and bounds checks pass");
  return 0;
}
