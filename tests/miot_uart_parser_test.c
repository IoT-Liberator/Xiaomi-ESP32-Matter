#include "miot_protocol.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static miot_protocol_t p;
static char output[8192];
static size_t out_length, reports, events, completions;
static miot_outcome_t last_outcome;
static int32_t codes[MIOT_BATCH_MAX];
static miot_request_t last_request;
static bool fail_write, reject_value, valid_time;
static uint16_t refuse_piid;

static bool write_cb(void *context, const char *bytes, size_t n) {
  (void)context;
  if (fail_write)
    return false;
  assert(n <= 512 && bytes[n - 1] == '\r');
  assert(out_length + n < sizeof(output));
  memcpy(output + out_length, bytes, n);
  out_length += n;
  output[out_length] = 0;
  return true;
}
static bool validate_cb(void *ctx, const miot_property_t *v) {
  (void)ctx;
  return !reject_value && !(refuse_piid && v->piid == refuse_piid);
}
static bool set_is_value_cb(void *ctx, const miot_property_t *v) {
  (void)ctx;
  return !(v->siid == 10 && v->piid == 8);
}
static void report_cb(void *ctx, const miot_property_t *v) {
  (void)ctx;
  (void)v;
  ++reports;
}
static bool event_refuse;
static int identities;
static bool event_cb(void *ctx, uint16_t s, uint16_t e, const miot_property_t *v, size_t n) {
  (void)ctx;
  assert(s && e);
  if (n)
    assert(v[0].siid == s);
  ++events;
  return !event_refuse;
}
static void identity_cb(void *ctx) {
  (void)ctx;
  ++identities;
}
static void complete_cb(void *ctx, const miot_request_t *r, miot_outcome_t outcome,
                        const int32_t *status) {
  (void)ctx;
  ++completions;
  last_outcome = outcome;
  last_request = *r;
  if (status)
    memcpy(codes, status, r->count * sizeof(*codes));
}
static bool time_cb(void *ctx, bool posix, char *reply, size_t n) {
  (void)ctx;
  snprintf(reply, n, "%s", posix ? "1800000000" : "2027-01-15 8:00:00");
  return valid_time;
}
static void reset(void) {
  miot_callbacks_t cb = {.write = write_cb,
                         .validate = validate_cb,
                         .set_is_value = set_is_value_cb,
                         .property = report_cb,
                         .event = event_cb,
                         .complete = complete_cb,
                         .time = time_cb,
                         .identity = identity_cb};
  miot_protocol_init(&p, &cb, "AABBCCDDEEFF", 0);
  p.version_asked = true; /* version_request() covers the first poll without a version */
  output[0] = 0;
  out_length = reports = events = completions = identities = 0;
  fail_write = reject_value = valid_time = event_refuse = false;
}
static void feed(const char *s, uint32_t now) {
  miot_protocol_feed(&p, (const uint8_t *)s, strlen(s), now);
}
static void expect(const char *s) {
  assert(strcmp(s, output) == 0);
  out_length = 0;
  output[0] = 0;
}
static miot_property_t prop(uint16_t s, uint16_t i, const char *v) {
  miot_property_t r = {.siid = s, .piid = i};
  if (v)
    snprintf(r.value, sizeof(r.value), "%s", v);
  return r;
}
static void scalars(void) {
  const char *good[] = {"true",
                        "false",
                        "0",
                        "-4",
                        "1.25",
                        "1e3",
                        "-2.5E-2",
                        "\"\"",
                        "\"a b,c\\\"d\\u0041\"",
                        "\"\\\\/\\b\\f\\n\\r\\t\""};
  const char *bad[] = {"",          "null",    "nan",        "inf",         "01",
                       "-",         ".2",      "1.",         "1e",          "1e+",
                       "1e9999",    "+1",      "0x10",       "true false",  "\"unterminated",
                       "\"a\"junk", "\"\\q\"", "\"\\u012\"", "\"\\uXXXX\"", "\"x\n\"",
                       "\"\\"};
  for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); ++i)
    assert(miot_scalar_valid(good[i]));
  for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i)
    assert(!miot_scalar_valid(bad[i]));
  assert(!miot_scalar_valid(NULL));
  char longval[150];
  memset(longval, '1', sizeof(longval));
  longval[149] = 0;
  assert(!miot_scalar_valid(longval));
}
/* An ESP32 restarted alone: the MCU polls without announcing itself, and is asked once for its
 * version line. */
static void version_request(void) {
  reset();
  p.version_asked = false;
  feed("get_down\r", 1);
  expect("down MIIO_mcu_version_req\r");
  feed("get_down\r", 2);
  expect("down none\r");
  feed("mcu_version 0100\r", 3);
  expect("ok\r");
  assert(!strcmp(p.mcu_version, "0100"));
  reset();
  p.version_asked = false;
  feed("mcu_version 0017\r", 1);
  expect("ok\r");
  feed("get_down\r", 2);
  expect("down none\r");
}
static void handshake(void) {
  reset();
  feed("model zhimi.airpurifier.mb3\rmcu_version 0012\rble_config set 123 0012\r", 1);
  expect("ok\rok\rok\r");
  /* Announced and not yet polled: starting, until its first poll (main/stm32_update_job.cpp). */
  miot_diagnostics_t d;
  miot_protocol_diagnostics(&p, &d);
  assert(d.peer_starting);
  feed("get_down\r", 1);
  expect("down none\r");
  miot_protocol_diagnostics(&p, &d);
  assert(!d.peer_starting);
  feed("model\rarch\rversion\rmac\rnet\rtime\rtime posix\r", 2);
  expect("zhimi.airpurifier.mb3\resp32\rhost-test\raabbccddeeff\runprov\r0\r0\r");
  feed("ble_config dump\r", 3);
  expect("[\"product id\":123,\"version\":0.1.0_0012]\r");
  valid_time = true;
  feed("time posix\rtime\r", 4);
  expect("1800000000\r2027-01-15 8:00:00\r");
  const char *bad[] = {"model other.product.x\r",
                       "model a..b\r",
                       "model .a.b\r",
                       "model a.b.\r",
                       "model a@.b.c\r",
                       "model abc\r",
                       "mcu_version 123\r",
                       "mcu_version 0a00\r",
                       "mcu_version\r",
                       "ble_config get\r",
                       "ble_config set 1 -000\r",
                       "ble_config set 65536\r",
                       "ble_config set -1\r",
                       "ble_config set 1 10000\r",
                       "time 2\r",
                       "net junk\r",
                       "unknown\r",
                       "get_down extra\r"};
  for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
    feed(bad[i], 5);
    expect("error\r");
  }
  feed("restore\rfactory\rreboot\rupdate_me\r", 6);
  expect("error\rerror\rerror\rerror\r");
  assert(p.denied_lifecycle == 4);
  assert(!miot_protocol_network(&p, "bogus"));
  assert(!miot_protocol_network(&p, NULL));
  assert(miot_protocol_network(&p, "local"));
  feed("get_down\rget_down\r", 7);
  expect("down MIIO_net_change local\rdown none\r");
  assert(miot_protocol_network(&p, "local"));
  feed("get_down\r", 8);
  expect("down none\r");
  /* Update steps (docs/UPDATE_PROGRESS.md): the stock token with an optional step. */
  assert(!miot_protocol_progress(&p, 101) && !miot_protocol_progress(&p, -2));
  assert(miot_protocol_progress(&p, 0));
  feed("get_down\r", 9);
  expect("down MIIO_net_change updating 0\r");
  assert(miot_protocol_progress(&p, 0)); /* unchanged: nothing new to send */
  feed("get_down\r", 9);
  expect("down none\r");
  assert(miot_protocol_progress(&p, 51) && miot_protocol_progress(&p, 100));
  feed("get_down\r", 10); /* only the latest step is sent */
  expect("down MIIO_net_change updating 100\r");
  assert(miot_protocol_progress(&p, 51)); /* a step down is sent as it is */
  feed("get_down\r", 10);
  expect("down MIIO_net_change updating 51\r");
  assert(miot_protocol_progress(&p, -1));
  feed("get_down\rnet\r", 11);
  expect("down MIIO_net_change updating\rupdating\r");
  assert(miot_protocol_network(&p, "updating")); /* the same token, already without a step */
  feed("get_down\r", 12);
  expect("down none\r");
  assert(miot_protocol_progress(&p, 7) && miot_protocol_network(&p, "updating"));
  feed("get_down\r", 12);
  expect("down MIIO_net_change updating\r");
  assert(miot_protocol_network(&p, "local"));
  feed("get_down\r", 13);
  expect("down MIIO_net_change local\r");
  miot_protocol_init(&p, NULL, "invalid", 0);
  assert(!strcmp(p.mac, "000000000000"));
  miot_protocol_init(&p, NULL, "gggggggggggg", 0);
  assert(!strcmp(p.mac, "000000000000"));
}
static void framing(void) {
  const char *line = "properties_changed 3 6 12 13 5 \"hello \\\"world\\\",ok\"\r";
  for (size_t split = 0; split <= strlen(line); ++split) {
    reset();
    miot_protocol_feed(&p, (const uint8_t *)line, split, 1);
    miot_protocol_feed(&p, (const uint8_t *)line + split, strlen(line) - split, 2);
    expect("ok\r");
    assert(reports == 2);
    assert(!strcmp(miot_protocol_cached(&p, 13, 5)->property.value, "\"hello \\\"world\\\",ok\""));
  }
  reset();
  feed("   neX\bt\r\nmac\r", 1);
  expect("unprov\raabbccddeeff\r");
  feed("neX\177t\r", 2);
  expect("unprov\r");
  feed("\b\177net\n", 3);
  expect("");
  feed("\r", 4);
  expect("unprov\r");
  feed("propert", 5);
  miot_protocol_tick(&p, 1005);
  feed("net\rnet\r", 1006);
  expect("error\runprov\r");
  char oversized[600];
  memset(oversized, 'x', sizeof(oversized));
  miot_protocol_feed(&p, (uint8_t *)oversized, sizeof(oversized), 1007);
  feed("net\rnet\r", 1008);
  expect("error\runprov\r");
  const uint8_t binary[] = {0x55, 0xaa, 0, 'n', 'e', 't', '\r'};
  miot_protocol_feed(&p, binary, sizeof(binary), 1009);
  expect("error\r");
  feed("properties_changed 3 6 \"bad\r", 1010);
  expect("error\r");
  char many[512] = "x";
  for (int i = 0; i < 65; ++i)
    strcat(many, " a");
  strcat(many, "\r");
  feed(many, 1011);
  expect("error\r");
  feed("\r", 1012);
  expect("error\r");
}
static void notifications(void) {
  reset();
  feed("properties_changed 3 6 1 3 7 50\r", 1);
  expect("ok\r");
  const char *bad[] = {"properties_changed\r",
                       "properties_changed 3 6 2 3 7\r",
                       "properties_changed 3 6 2 3 7 nan\r",
                       "properties_changed 3 6 2 3 6 3\r",
                       "properties_changed 0 6 5\r",
                       "properties_changed 65536 6 5\r",
                       "properties_changed 2x 6 5\r"};
  for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
    feed(bad[i], 2);
    expect("error\r");
  }
  assert(reports == 2);
  assert(!strcmp(miot_protocol_cached(&p, 3, 6)->property.value, "1"));
  /* A well-formed value the map refuses is dropped alone: the line is answered ok. */
  reject_value = true;
  feed("properties_changed 3 6 2\r", 3);
  expect("ok\r");
  assert(p.diagnostics.refused_values == 1 && reports == 2);
  assert(!strcmp(miot_protocol_cached(&p, 3, 6)->property.value, "1"));
  reject_value = false;
  feed("event_occured 8 1\revent_occured 15 1 1 \"power\"\r", 4);
  expect("ok\rok\r");
  assert(events == 2);
  assert(!miot_protocol_cached(&p, 15, 1));
  feed("event_occured 0 1\revent_occured 15 1 1\revent_occured 15 1 1 true 1 false\revent_occured "
       "15 1 1 null\r",
       5);
  expect("error\rerror\rerror\rerror\r");
  p.callbacks.event = NULL;
  feed("event_occured 8 1\r", 6);
  expect("error\r");
  reset();
  char batch[512] = "properties_changed";
  for (int i = 1; i <= 21; ++i) {
    char part[24];
    snprintf(part, sizeof(part), " 20 %d %d", i, i);
    strcat(batch, part);
  }
  strcat(batch, "\r");
  feed(batch, 1);
  expect("ok\r");
  assert(reports == 21);
  reset();
  for (int i = 1; i <= 64; ++i) {
    char l[64];
    snprintf(l, sizeof(l), "properties_changed 20 %d 1\r", i);
    feed(l, (uint32_t)i);
    expect("ok\r");
  }
  feed("properties_changed 20 1 2 20 65 1\r", 65);
  expect("error\r");
  assert(!strcmp(miot_protocol_cached(&p, 20, 1)->property.value, "1"));
}
static void transactions(void) {
  reset();
  miot_property_t v[2] = {prop(2, 2, "true"), prop(2, 5, "2")};
  assert(miot_protocol_enqueue(&p, MIOT_SET, v, 2, 0));
  feed("get_down\r", 0);
  expect("down set_properties 2 2 true 2 5 2\r");
  feed("get_down\rresult 2 2 0\rresult 2 2 0 9 9 0\rresult 2 2 0 2 2 0\r", 1);
  expect("error\rerror\rerror\rerror\r");
  assert(p.active);
  feed("result 2 5 -4001 2 2 0\r", 2);
  expect("ok\r");
  assert(!p.active && completions == 1 && last_outcome == MIOT_REJECTED && codes[1] == -4001);
  assert(reports == 0);
  // A write never adds to the cache: 2:2 was taken, but never read before.
  assert(!miot_protocol_cached(&p, 2, 2));
  assert(miot_protocol_enqueue(&p, MIOT_GET, v, 2, 3));
  feed("get_down\r", 3);
  expect("down none\r");
  feed("get_down\r", 500);
  expect("down get_properties 2 2 2 5\r");
  feed("result 2 2 0\rresult 2 2 0 true 2 5 2147483648\r", 501);
  expect("error\rerror\r");
  feed("result 2 2 0 true 2 5 -4001\r", 502);
  expect("ok\r");
  assert(reports == 1 && last_outcome == MIOT_REJECTED);
  feed("result 2 2 0\r", 503);
  expect("error\r");
  assert(miot_protocol_enqueue(&p, MIOT_SET, v, 1, 600));
  feed("get_down\r", 1000);
  expect("down set_properties 2 2 true\r");
  feed("result 2 2 0\r", 1001);
  expect("ok\r");
  assert(last_outcome == MIOT_DONE && reports == 1);
  // The write the MCU took is in the cache at once, without a report.
  assert(!strcmp(miot_protocol_cached(&p, 2, 2)->property.value, "true") &&
         miot_protocol_cached(&p, 2, 2)->updated_ms == 1001);
  miot_property_t action = prop(8, 2, NULL);
  assert(miot_protocol_enqueue(&p, MIOT_ACTION, &action, 1, 1100));
  feed("get_down\r", 1500);
  expect("down action 8 2\r");
  feed("result 8 1 0\rresult 8 2 -1 1 true\rresult 8 2 0 1\r", 1501);
  expect("error\rerror\rerror\r");
  feed("result 8 2 0 1 \"power\"\r", 1502);
  expect("ok\r");
  assert(reports == 2 && !p.active);
  assert(miot_protocol_enqueue(&p, MIOT_ACTION, &action, 1, 1600));
  feed("get_down\r", 2000);
  expect("down action 8 2\r");
  feed("result 8 2 -4001\r", 2001);
  expect("ok\r");
  assert(last_outcome == MIOT_REJECTED);
  // A measured property keeps its reading: the write set the target, not the rpm.
  miot_property_t rpm = prop(10, 8, "1200");
  assert(miot_protocol_enqueue(&p, MIOT_GET, &rpm, 1, 3000));
  feed("get_down\r", 3500);
  expect("down get_properties 10 8\r");
  feed("result 10 8 0 900\r", 3501);
  expect("ok\r");
  assert(miot_protocol_enqueue(&p, MIOT_SET, &rpm, 1, 3502));
  feed("get_down\r", 4000);
  expect("down set_properties 10 8 1200\r");
  feed("result 10 8 0\r", 4001);
  expect("ok\r");
  assert(!strcmp(miot_protocol_cached(&p, 10, 8)->property.value, "900") &&
         miot_protocol_cached(&p, 10, 8)->updated_ms == 3501);
}
static void limits_and_failures(void) {
  reset();
  miot_property_t v = prop(2, 2, "true");
  assert(!miot_protocol_enqueue(&p, MIOT_GET, NULL, 1, 0));
  assert(!miot_protocol_enqueue(&p, MIOT_GET, &v, 0, 0));
  assert(!miot_protocol_enqueue(&p, (miot_operation_t)-1, &v, 1, 0));
  assert(!miot_protocol_enqueue(&p, (miot_operation_t)9, &v, 1, 0));
  miot_property_t bad = prop(0, 2, "true");
  assert(!miot_protocol_enqueue(&p, MIOT_SET, &bad, 1, 0));
  bad = prop(2, 2, "true\rnet");
  assert(!miot_protocol_enqueue(&p, MIOT_SET, &bad, 1, 0));
  memset(bad.value, 'x', sizeof(bad.value));
  assert(!miot_protocol_enqueue(&p, MIOT_SET, &bad, 1, 0));
  miot_property_t batch[MIOT_BATCH_MAX];
  for (size_t i = 0; i < MIOT_BATCH_MAX; ++i) {
    batch[i] = prop(20, (uint16_t)i + 1, NULL);
    memset(batch[i].value, '1', 127);
    batch[i].value[127] = 0;
  }
  assert(!miot_protocol_enqueue(&p, MIOT_SET, batch, MIOT_BATCH_MAX, 0));
  assert(!miot_protocol_enqueue(&p, MIOT_ACTION, batch, 2, 0));
  batch[1] = batch[0];
  assert(!miot_protocol_enqueue(&p, MIOT_GET, batch, 2, 0));
  for (int i = 0; i < MIOT_QUEUE_MAX; ++i)
    assert(miot_protocol_enqueue(&p, MIOT_GET, &v, 1, 0));
  assert(!miot_protocol_enqueue(&p, MIOT_GET, &v, 1, 0));
  feed("get_down\r", 4000);
  expect("down none\r");
  assert(completions == MIOT_QUEUE_MAX && !p.desynchronized);
  assert(miot_protocol_enqueue(&p, MIOT_SET, &v, 1, 4001));
  v = prop(2, 2, "false");
  assert(miot_protocol_enqueue(&p, MIOT_SET, &v, 1, 4002));
  assert(p.queue_count == 1);
  feed("get_down\r", 4003);
  expect("down set_properties 2 2 false\r");
  miot_protocol_tick(&p, 8002);
  /* As stock: the write expires and the link is released; its setting is read again once its
   * ids are off quarantine, and its late answer completes nothing. */
  assert(last_outcome == MIOT_EXPIRED && !p.desynchronized && p.diagnostics.expired_writes == 1);
  assert(p.queue_count == 1 && p.queue[0].operation == MIOT_GET);
  feed("result 2 2 0\rget_down\rproperties_changed 2 2 false\r", 8003);
  expect("error\rdown none\rok\r");
  assert(p.diagnostics.late_results == 1 && !p.active);
  feed("get_down\r", 8002 + MIOT_QUARANTINE_MS);
  expect("down get_properties 2 2\r");
  feed("result 2 2 0 false\r", 8003 + MIOT_QUARANTINE_MS);
  expect("ok\r");
  assert(last_outcome == MIOT_DONE && last_request.operation == MIOT_GET);
  reset();
  miot_protocol_heartbeat(&p, true, 0);
  miot_protocol_tick(&p, 59999);
  assert(p.queue_count == 0);
  miot_protocol_tick(&p, 60000);
  feed("get_down\r", 60000);
  expect("down set_properties 13 9 60\r");
  feed("result 13 9 0\r", 60001);
  expect("ok\r");
  miot_protocol_heartbeat(&p, false, 60002);
  miot_protocol_tick(&p, 120002);
  assert(!p.queue_count);
  reset();
  assert(miot_protocol_enqueue(&p, MIOT_SET, &v, 1, 0));
  fail_write = true;
  feed("get_down\r", 1);
  assert(p.desynchronized && last_outcome == MIOT_IO_ERROR);
  reset();
  assert(miot_protocol_enqueue(&p, MIOT_SET, &v, 1, 0));
  feed("get_down\r", 1);
  expect("down set_properties 2 2 false\r");
  fail_write = true;
  feed("result 2 2 0\r", 2);
  assert(last_outcome == MIOT_IO_ERROR);
  reset();
  feed("error \"failure\",-4001\r", 0);
  expect("error\r");
  assert(miot_protocol_enqueue(&p, MIOT_SET, &v, 1, 0));
  feed("get_down\r", 0);
  expect("down set_properties 2 2 false\r");
  feed("error \"failure\",-4001\r", 1);
  expect("error\r");
  assert(p.desynchronized);
  reset();
  assert(miot_protocol_enqueue(&p, MIOT_GET, &v, 1, UINT32_MAX - 2000));
  feed("get_down\r", UINT32_MAX - 1000);
  expect("down get_properties 2 2\r");
  miot_protocol_tick(&p, 2000);
  /* The deadline holds across the wrap; an unanswered read is abandoned, not latched. */
  assert(!p.desynchronized && last_outcome == MIOT_EXPIRED && p.diagnostics.abandoned_reads == 1);
}
static void queue_regressions(void) {
  reset();
  miot_property_t power = prop(2, 2, "true"), mode = prop(2, 5, "2"), off = prop(2, 2, "false");
  assert(miot_protocol_enqueue(&p, MIOT_SET, &power, 1, 0));
  miot_protocol_tick(&p, 4000);
  assert(completions == 1 && last_outcome == MIOT_EXPIRED && p.queue_count == 0 &&
         !p.desynchronized);
  reset();
  assert(miot_protocol_enqueue(&p, MIOT_SET, &power, 1, 0));
  feed("get_down\r", 0);
  expect("down set_properties 2 2 true\r");
  assert(miot_protocol_enqueue(&p, MIOT_SET, &mode, 1, 1));
  miot_protocol_tick(&p, 4000);
  /* The sent write expires alone: the queued one keeps its place, and the read of 2:2 follows. */
  assert(completions == 1 && last_outcome == MIOT_EXPIRED && p.queue_count == 2 &&
         !p.desynchronized);
  feed("get_down\r", 4000);
  expect("down set_properties 2 5 2\r");
  /* A late answer to the expired write cannot complete the request now on the line. */
  feed("result 2 2 0\r", 4000);
  expect("error\r");
  assert(completions == 1 && p.active && p.diagnostics.late_results == 1);
  feed("result 2 5 0\r", 4000);
  expect("ok\r");
  assert(completions == 2 && last_outcome == MIOT_DONE && last_request.properties[0].piid == 5);
  reset();
  assert(miot_protocol_enqueue(&p, MIOT_SET, &power, 1, 0));
  assert(miot_protocol_enqueue(&p, MIOT_SET, &mode, 1, 1));
  assert(miot_protocol_enqueue(&p, MIOT_SET, &off, 1, 2));
  assert(p.queue_count == 3);
  feed("get_down\rresult 2 2 0\r", 3);
  expect("down set_properties 2 2 true\rok\r");
  feed("get_down\rresult 2 5 0\r", 503);
  expect("down set_properties 2 5 2\rok\r");
  feed("get_down\r", 1003);
  expect("down set_properties 2 2 false\r");
  reset();
  assert(miot_protocol_enqueue(&p, MIOT_SET, &power, 1, 0));
  assert(miot_protocol_enqueue(&p, MIOT_SET, &mode, 1, 1));
  fail_write = true;
  feed("get_down\r", 2);
  assert(completions == 2 && p.queue_count == 0 && last_outcome == MIOT_CANCELLED);
}

static miot_lifecycle_t life;
static uint32_t life_now;
static bool lifecycle_cb(void *context, miot_lifecycle_action_t action,
                         miot_lifecycle_phase_t phase) {
  (void)context;
  if (phase == MIOT_LIFE_RESERVE)
    return miot_lifecycle_reserve(&life, action, life_now);
  miot_lifecycle_finish(&life, phase == MIOT_LIFE_COMMIT);
  return true;
}
static bool ready_cb(void *ctx, const miot_request_t *request, const int32_t *status) {
  (void)ctx;
  return status && request->count == 2 && status[0] == 0 && status[1] == 0;
}
static void reset_cb(void *ctx) {
  (void)ctx;
  ++events;
}
static void lifecycle_and_recovery(void) {
  reset();
  life = (miot_lifecycle_t){0};
  life_now = 0;
  p.callbacks.lifecycle = lifecycle_cb;
  feed("restore extra\rfactory\rupdate_me\r", 0);
  expect("error\rerror\rerror\r");
  feed("restore\r", 1);
  expect("ok\r");
  assert(miot_lifecycle_take(&life, 3999) == MIOT_LIFE_NONE);
  assert(miot_lifecycle_take(&life, 4000) == MIOT_LIFE_FACTORY_RESET);
  feed("restore\r", 2);
  expect("error\r");
  life_now = 30000;
  fail_write = true;
  feed("reboot\r", 30000);
  assert(miot_lifecycle_take(&life, 40000) == MIOT_LIFE_NONE && p.desynchronized);
  reset();
  p.callbacks.recovery_ready = ready_cb;
  p.callbacks.session_reset = reset_cb;
  miot_property_t props[] = {prop(2, 2, ""), prop(2, 5, "")};
  assert(miot_protocol_enqueue(&p, MIOT_SET, (miot_property_t[]){prop(2, 2, "true")}, 1, 0));
  miot_protocol_rx_loss(&p, 1);
  assert(!p.desynchronized && p.readback_required && p.queue_count == 0 && events == 1);
  assert(!miot_protocol_enqueue(&p, MIOT_SET, (miot_property_t[]){prop(2, 2, "true")}, 1, 2));
  assert(miot_protocol_enqueue(&p, MIOT_GET, props, 2, 2));
  feed("discarded tail\rget_down\r", 3);
  expect("error\rdown get_properties 2 2 2 5\r");
  feed("result 2 2 0 true 2 5 0 0\r", 4);
  expect("ok\r");
  assert(!p.readback_required && p.diagnostics.recoveries == 1);
  assert(miot_protocol_enqueue(&p, MIOT_GET, props, 2, 503));
  feed("get_down\r", 503);
  expect("down get_properties 2 2 2 5\r");
  miot_protocol_rx_loss(&p, 504);
  /* Bytes lost while a read is on the line: no latch; the read is abandoned at its deadline. */
  assert(!p.desynchronized && p.active && p.readback_required);
  miot_protocol_tick(&p, 503 + MIOT_RPC_MS);
  assert(!p.active && !p.desynchronized && p.diagnostics.abandoned_reads == 1);
  assert(miot_protocol_enqueue(&p, MIOT_GET, props, 2, 100004));
  feed("\rget_down\rresult 2 2 0 false 2 5 0 0\r", 100005);
  expect("error\rdown get_properties 2 2 2 5\rok\r");
  assert(!p.readback_required && p.diagnostics.recoveries == 2);
  /* Bytes lost while a write is on the line: it expires as an unanswered write (quarantine and a
   * read of its ids), and the link stays usable. */
  assert(miot_protocol_enqueue(&p, MIOT_SET, (miot_property_t[]){prop(2, 2, "true")}, 1, 100600));
  feed("get_down\r", 100600);
  expect("down set_properties 2 2 true\r");
  miot_protocol_rx_loss(&p, 100601);
  assert(!p.desynchronized && p.active);
  miot_protocol_tick(&p, 100600 + MIOT_RPC_MS);
  assert(!p.active && !p.desynchronized && p.diagnostics.expired_writes == 1 && p.quarantine);
  miot_diagnostics_t d;
  miot_protocol_diagnostics(&p, &d);
  /* Readback pending (state 1) until the core is read again; never latched (state 2). */
  assert(d.state == 1 && d.fault == MIOT_FAULT_NONE && d.recoveries == 2 && d.rx_errors == 3);
}
/* An older MCU build's `mlink` offer is an unknown verb: `error`, no desync, the line is consumed
 * whole and what follows is MIIO (docs/MIIO_EXTENSIONS.md section 2). */
static void mlink_offer(void) {
  miot_property_t g = prop(2, 2, NULL);
  miot_diagnostics_t d;
  const char *chunk = "mlink 0 2\rnet\r";
  reset();
  feed("mlink 0 2\r", 50);
  expect("error\r");
  miot_protocol_diagnostics(&p, &d);
  assert(!p.desynchronized && d.fault == MIOT_FAULT_NONE && d.state == 0);
  assert(miot_protocol_enqueue(&p, MIOT_GET, &g, 1, 51));
  feed("get_down\r", 51);
  expect("down get_properties 2 2\r");
  assert(p.active);
  feed("mlink 0 4\r", 52);
  expect("error\r");
  assert(p.active && !p.desynchronized);
  reset();
  assert(miot_protocol_feed(&p, (const uint8_t *)chunk, strlen(chunk), 60) == strlen(chunk));
  expect("error\runprov\r");
  assert(!p.desynchronized);
}
/* The owner's additions for docs/MIIO_EXTENSIONS.md: the event verdict, the `model` hook, internal
 * requests outside the public schema and the pending-SET query. */
static void extension_hooks(void) {
  miot_property_t set = prop(91, 20, "\"\"");
  miot_property_t power = prop(2, 2, "true");
  reset();
  feed("event_occured 91 1\r", 10);
  expect("ok\r");
  event_refuse = true;
  feed("event_occured 91 1\r", 11);
  expect("error\r");
  assert(events == 2 && !p.desynchronized);
  feed("model zhimi.airpurifier.mb3\r", 12);
  expect("ok\r");
  assert(identities == 1);
  feed("model zhimi.airpurifier.mb4\r", 13);
  expect("error\r");
  assert(identities == 1);
  p.callbacks.validate_request = NULL;
  assert(miot_protocol_enqueue_internal(&p, MIOT_SET, &set, 1, 14, 0x80000001u));
  assert(miot_protocol_set_pending(&p, 91, 20) && !miot_protocol_set_pending(&p, 2, 2));
  assert(miot_protocol_enqueue(&p, MIOT_SET, &power, 1, 14));
  assert(miot_protocol_set_pending(&p, 2, 2));
  feed("get_down\r", 15);
  expect("down set_properties 91 20 \"\"\r");
  assert(miot_protocol_set_pending(&p, 91, 20));
  feed("result 91 20 0\r", 16);
  expect("ok\r");
  assert(completions == 1 && last_request.completion_id == 0x80000001u);
  assert(!miot_protocol_set_pending(&p, 91, 20) && miot_protocol_set_pending(&p, 2, 2));
}
/* Queue entries store a request more compactly than miot_request_t. Whatever fits one wire
 * line must still be queued, sent and reported back unchanged, for all eight entries at once. */
_Static_assert(sizeof(miot_queued_t) <= 532, "queue entry grew");
_Static_assert(sizeof(((miot_protocol_t *)0)->queue) == MIOT_QUEUE_MAX * sizeof(miot_queued_t),
               "queue holds compact entries");
static void longest_request(miot_property_t v[4], char fill, char *line, size_t line_size) {
  /* `down set_properties` and four ` S P VALUE` groups: 19 + 3 * (5 + 127) + (5 + 91) = 511. */
  static const size_t lengths[4] = {MIOT_VALUE_MAX, MIOT_VALUE_MAX, MIOT_VALUE_MAX, 91};
  int used = snprintf(line, line_size, "down set_properties");
  for (size_t i = 0; i < 4; ++i) {
    v[i] = prop((uint16_t)(i + 1), (uint16_t)(9 - i), NULL);
    memset(v[i].value, fill + (char)i, lengths[i]);
    v[i].value[0] = v[i].value[lengths[i] - 1] = '"';
    v[i].value[lengths[i]] = 0;
    used += snprintf(line + used, line_size - (size_t)used, " %u %u %s", v[i].siid, v[i].piid,
                     v[i].value);
  }
  assert(used == MIOT_LINE_MAX);
  line[used] = '\r';
  line[used + 1] = 0;
}
static void queue_storage(void) {
  reset();
  miot_property_t v[4], extra[4];
  char line[MIOT_LINE_MAX + 2];
  for (unsigned n = 0; n < MIOT_QUEUE_MAX; ++n) {
    longest_request(v, (char)('a' + n), line, sizeof(line));
    assert(miot_protocol_enqueue_tracked(&p, MIOT_SET, v, 4, 0, 100 + n));
  }
  assert(p.queue_count == MIOT_QUEUE_MAX);
  longest_request(extra, 'z', line, sizeof(line));
  assert(!miot_protocol_enqueue(&p, MIOT_SET, extra, 4, 0)); /* Ninth request: queue full. */
  for (unsigned n = 0; n < MIOT_QUEUE_MAX; ++n) {
    longest_request(v, (char)('a' + n), line, sizeof(line));
    feed("get_down\r", 500 * n);
    expect(line);
    feed("result 1 9 0 2 8 0 3 7 0 4 6 0\r", 500 * n + 1);
    expect("ok\r");
    assert(completions == n + 1 && last_outcome == MIOT_DONE);
    assert(last_request.operation == MIOT_SET && last_request.count == 4 &&
           last_request.completion_id == 100 + n && last_request.created_ms == 0);
    assert(!memcmp(last_request.properties, v, sizeof(v)));
  }
  assert(p.queue_count == 0 && !p.active);

  /* One character more does not fit a wire line and was never accepted. */
  reset();
  longest_request(v, 'a', line, sizeof(line));
  v[3].value[90] = 'x';
  v[3].value[91] = '"';
  v[3].value[92] = 0;
  assert(!miot_protocol_enqueue(&p, MIOT_SET, v, 4, 0) && p.queue_count == 0);
  /* Eight values of the smallest size, and one value of the largest. */
  miot_property_t eight[MIOT_BATCH_MAX];
  for (unsigned i = 0; i < MIOT_BATCH_MAX; ++i)
    eight[i] = prop(65535, (uint16_t)(65535 - i), "0");
  assert(miot_protocol_enqueue(&p, MIOT_SET, eight, MIOT_BATCH_MAX, 0));
  feed("get_down\r", 0);
  expect("down set_properties 65535 65535 0 65535 65534 0 65535 65533 0 65535 65532 0 65535 65531 0"
         " 65535 65530 0 65535 65529 0 65535 65528 0\r");
  feed("result 65535 65535 0 65535 65534 0 65535 65533 0 65535 65532 0 65535 65531 0 65535 65530 0"
       " 65535 65529 0 65535 65528 0\r",
       1);
  expect("ok\r");
  assert(last_outcome == MIOT_DONE && !memcmp(last_request.properties, eight, sizeof(eight)));

  /* Requests that expire or are cancelled in the queue are reported back whole as well. */
  reset();
  longest_request(v, 'k', line, sizeof(line));
  assert(miot_protocol_enqueue_tracked(&p, MIOT_SET, v, 4, 10, 7));
  miot_protocol_tick(&p, 10 + MIOT_RPC_MS);
  assert(completions == 1 && last_outcome == MIOT_EXPIRED && last_request.completion_id == 7 &&
         last_request.created_ms == 10 && !memcmp(last_request.properties, v, sizeof(v)));
  assert(miot_protocol_enqueue_tracked(&p, MIOT_SET, v, 4, 5000, 8));
  miot_protocol_rx_loss(&p, 5001);
  assert(completions == 2 && last_outcome == MIOT_CANCELLED && last_request.completion_id == 8 &&
         !memcmp(last_request.properties, v, sizeof(v)));

  /* An unsent single write replaced by a shorter or a longer one leaves no trace of the old. */
  reset();
  miot_property_t text = prop(13, 5, NULL);
  memset(text.value, 'q', MIOT_VALUE_MAX);
  text.value[0] = text.value[MIOT_VALUE_MAX - 1] = '"';
  miot_property_t flag = prop(13, 5, "true");
  assert(miot_protocol_enqueue(&p, MIOT_SET, &text, 1, 0));
  assert(miot_protocol_enqueue(&p, MIOT_SET, &flag, 1, 0) && p.queue_count == 1);
  feed("get_down\r", 0);
  expect("down set_properties 13 5 true\r");
  feed("result 13 5 0\r", 1);
  expect("ok\r");
  assert(!memcmp(last_request.properties, &flag, sizeof(flag)));
  assert(miot_protocol_enqueue(&p, MIOT_SET, &flag, 1, 2));
  assert(miot_protocol_enqueue(&p, MIOT_SET, &text, 1, 2) && p.queue_count == 1);
  feed("get_down\r", 600);
  snprintf(line, sizeof(line), "down set_properties 13 5 %s\r", text.value);
  expect(line);
  feed("result 13 5 0\r", 601);
  expect("ok\r");
  assert(!memcmp(last_request.properties, &text, sizeof(text)));

  /* GET and ACTION put no value on the wire: none is kept, and none is reported back. */
  miot_property_t stray = prop(2, 2, "true");
  assert(miot_protocol_enqueue(&p, MIOT_GET, &stray, 1, 700));
  feed("get_down\r", 1200);
  expect("down get_properties 2 2\r");
  feed("result 2 2 0 false\r", 1201);
  expect("ok\r");
  assert(last_outcome == MIOT_DONE && last_request.operation == MIOT_GET &&
         last_request.properties[0].siid == 2 && last_request.properties[0].piid == 2 &&
         last_request.properties[0].value[0] == 0);
}
/* A GET whose answer never came (the MCU sent its own request in the answer's place, or the
 * line was lost) changes nothing on the MCU: it is abandoned at its deadline without the latch,
 * and the link reads the core again (docs/MIOT_PROTOCOL.md). A SET or ACTION still latches. */
static void lost_read(void) {
  reset();
  miot_property_t core[2] = {prop(2, 2, NULL), prop(2, 5, NULL)};
  assert(miot_protocol_enqueue(&p, MIOT_GET, core, 2, 0));
  feed("get_down\r", 0);
  expect("down get_properties 2 2 2 5\r");
  feed("net\r", 20);
  assert(out_length && p.active);
  expect(output);
  feed("get_down\r", 1000);
  expect("error\r"); /* still waiting for the answer */
  miot_protocol_tick(&p, MIOT_RPC_MS);
  assert(last_outcome == MIOT_EXPIRED && !p.active && !p.desynchronized && p.readback_required);
  assert(p.diagnostics.abandoned_reads == 1);
  feed("get_down\r", MIOT_RPC_MS + 1);
  assert(strcmp(output, "error\r") != 0);
  expect(output);
  /* The next snapshot reads the core again, and the link is whole once it is answered. */
  assert(miot_protocol_enqueue(&p, MIOT_GET, core, 2, MIOT_RPC_MS + 2));
  feed("get_down\r", MIOT_RPC_MS + 600);
  expect("down get_properties 2 2 2 5\r");
  feed("result 2 2 0 true 2 5 0 2\r", MIOT_RPC_MS + 620);
  expect("ok\r");
  assert(last_outcome == MIOT_DONE && !p.desynchronized);
}

/* An ACTION that expires (owner's decision of 2026-12-09, as stock): released, reported
 * expired (its result unknown), nothing retried and nothing read for it. The same action asked
 * again waits off the line until the quarantine ends, so the late answer to the first one,
 * arriving meanwhile, cannot complete the second. */
static void expired_action_late_result(void) {
  reset();
  miot_property_t toggle = prop(8, 1, NULL);
  assert(miot_protocol_enqueue(&p, MIOT_ACTION, &toggle, 1, 0));
  feed("get_down\r", 0);
  expect("down action 8 1\r");
  miot_protocol_tick(&p, MIOT_RPC_MS);
  assert(last_outcome == MIOT_EXPIRED && last_request.operation == MIOT_ACTION && !p.active);
  assert(!p.desynchronized && p.queue_count == 0 && completions == 1);
  /* Asked again at once: it waits, the link answers the poll with nothing. */
  assert(miot_protocol_enqueue(&p, MIOT_ACTION, &toggle, 1, MIOT_RPC_MS + 1));
  feed("get_down\r", MIOT_RPC_MS + 600);
  expect("down none\r");
  /* The first action's answer comes late: dropped, the second still waits unsent. */
  feed("result 8 1 0\r", MIOT_RPC_MS + 700);
  expect("error\r");
  assert(completions == 1 && p.diagnostics.late_results == 1 && p.queue_count == 1);
  /* After the quarantine the second goes out and its own answer completes it. */
  feed("get_down\r", MIOT_RPC_MS + MIOT_QUARANTINE_MS);
  expect("down action 8 1\r");
  feed("result 8 1 0\r", MIOT_RPC_MS + MIOT_QUARANTINE_MS + 10);
  expect("ok\r");
  assert(completions == 2 && last_outcome == MIOT_DONE);
}

/* One out-of-range value in a group read (a 10:8 of 36135 from the emulated MCU): that element
 * is refused alone (MIOT_VALUE_REFUSED), the others are taken, the link stays usable. */
static void refused_element(void) {
  reset();
  miot_property_t ids[] = {prop(2, 2, NULL), prop(10, 8, NULL)};
  assert(miot_protocol_enqueue(&p, MIOT_GET, ids, 2, 0));
  feed("get_down\r", 0);
  expect("down get_properties 2 2 10 8\r");
  refuse_piid = 8;
  feed("result 2 2 0 true 10 8 0 36135\r", 1);
  refuse_piid = 0;
  expect("ok\r");
  assert(completions == 1 && !p.active && p.diagnostics.refused_values == 1);
  assert(last_outcome == MIOT_REJECTED && codes[0] == 0 && codes[1] == MIOT_VALUE_REFUSED);
  assert(miot_protocol_cached(&p, 2, 2) && !miot_protocol_cached(&p, 10, 8));
  feed("get_down\r", 600);
  expect("down none\r");
}

int main(void) {
  scalars();
  version_request();
  handshake();
  framing();
  notifications();
  transactions();
  limits_and_failures();
  queue_regressions();
  lost_read();
  expired_action_late_result();
  refused_element();
  queue_storage();
  lifecycle_and_recovery();
  mlink_offer();
  extension_hooks();
  puts("ASCII protocol tests passed");
}
