/* Host-only contract tests for the released instance of mijia.vacuum.v2. */
#include "rvc_spec.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
static miot_property_t property(uint16_t s, uint16_t p, const char *value) {
  miot_property_t r = {.siid = s, .piid = p};
  assert(strlen(value) < sizeof r.value);
  strcpy(r.value, value);
  return r;
}

static void check_value(unsigned s, unsigned p, const char *value, bool write, bool report) {
  miot_property_t v = property(s, p, value);
  assert(rvc_spec_request(MIOT_SET, &v) == write);
  assert(rvc_spec_report(&v) == report);
}

static void numeric_properties(void) {
  static const struct {
    unsigned s, p;
    const char *lo, *hi, *above;
    bool write, report, boolean;
  } ranges[] = {
      {2, 1, "1", "6", "7", false, true, false},
      {2, 2, "0", "12", "13", false, true, false},
      {2, 4, "1", "3", "4", true, true, false},
      {2, 5, "1", "3", "4", true, true, false},
      {2, 6, "0", "3", "4", true, true, false},
      {3, 1, "0", "100", "101", false, true, false},
      {3, 2, "0", "2", "3", false, true, false},
      {4, 1, "0", "1", "2", true, true, true},
      {4, 2, "0", "100", "101", true, true, false},
      {8, 1, "0", "4", "5", true, false, false},
      {9, 1, "0", "65535", "65536", false, true, false},
      {9, 2, "0", "65535", "65536", false, true, false},
      {9, 3, "0", "4294967295", "4294967296", false, true, false},
      {9, 4, "0", "4294967295", "4294967296", false, true, false},
      {9, 5, "0", "65535", "65536", false, true, false},
      {11, 1, "0", "100", "101", false, true, false},
      {11, 2, "0", "18000", "18001", false, true, false},
      {12, 1, "0", "8", "9", true, true, false},
      {12, 2, "0", "1", "2", true, true, true},
      {14, 1, "0", "100", "101", false, true, false},
      {14, 2, "0", "18000", "18001", false, true, false},
      {15, 1, "0", "100", "101", false, true, false},
      {15, 2, "0", "9000", "9001", false, true, false},
      {16, 1, "0", "1", "2", false, true, true},
  };
  static const char *invalid[] = {"", "-1", "+1", "1.0", "1e0", "01", " 1", "1 ", "\"1\"", "null", "TRUE"};
  for (size_t i = 0; i < COUNT(ranges); ++i) {
    unsigned s = ranges[i].s, p = ranges[i].p;
    bool write = ranges[i].write, report = ranges[i].report, boolean = ranges[i].boolean;
    miot_property_t get = property(s, p, "");
    assert(rvc_spec_request(MIOT_GET, &get) == report); // all numeric RN except write-only 8.1
    assert(rvc_spec_access(s, p) == ((report ? RVC_SPEC_READ | RVC_SPEC_REPORT : 0) |
                                    (write ? RVC_SPEC_WRITE : 0)));
    check_value(s, p, ranges[i].lo, write, report);
    check_value(s, p, ranges[i].hi, write, report);
    check_value(s, p, ranges[i].above, false, false);
    if (!strcmp(ranges[i].lo, "1"))
      check_value(s, p, "0", false, false);
    check_value(s, p, "true", write && boolean, report && boolean);
    check_value(s, p, "false", write && boolean, report && boolean);
    for (size_t j = 0; j < COUNT(invalid); ++j)
      check_value(s, p, invalid[j], false, false);
  }
  miot_property_t no_nul = property(2, 4, "");
  memset(no_nul.value, '1', sizeof no_nul.value);
  assert(!rvc_spec_report(&no_nul) && !rvc_spec_request(MIOT_SET, &no_nul));
  check_value(9, 3, "18446744073709551617", false, false);
}

static void inventory(void) {
  unsigned total = 0, local = 0, gets = 0, writes = 0, reports = 0, arguments = 0;
  for (unsigned s = 0; s <= 16; ++s) {
    for (unsigned p = 0; p <= 6; ++p) {
      unsigned flags = rvc_spec_access(s, p);
      total += flags != 0;
      local += (flags & RVC_SPEC_LOCAL) != 0;
      writes += (flags & RVC_SPEC_WRITE) != 0;
      reports += (flags & RVC_SPEC_REPORT) != 0;
      arguments += (flags & RVC_SPEC_EVENT) != 0;
      miot_property_t v = property(s, p, "");
      gets += rvc_spec_request(MIOT_GET, &v);
      if (!flags || s == 1) {
        assert(!rvc_spec_request(MIOT_GET, &v));
        check_value(s, p, "\"local\"", false, false);
        check_value(s, p, "1", false, false);
      }
    }
  }
  assert(total == 31 && local == 4 && gets == 23 && writes == 8 && reports == 24 && arguments == 3);
  for (unsigned p = 1; p <= 4; ++p)
    assert(rvc_spec_access(1, p) == (RVC_SPEC_LOCAL | RVC_SPEC_READ));
  assert(rvc_spec_access(7, 1) == (RVC_SPEC_REPORT | RVC_SPEC_EVENT));
  assert(rvc_spec_access(9, 6) == RVC_SPEC_EVENT && rvc_spec_access(16, 2) == RVC_SPEC_EVENT);
  assert(!rvc_spec_access(0x102, 1) && !rvc_spec_access(2, 0x101));
  miot_property_t v = property(2, 4, "1");
  assert(!rvc_spec_request(MIOT_GET, &v));
  assert(!rvc_spec_request((miot_operation_t)99, &v));
  assert(!rvc_spec_request(MIOT_SET, NULL) && !rvc_spec_report(NULL));
  puts("PASS 31 properties: 4 local, 23 MCU reads, 8 writes, 24 reports, 3 event arguments");
}

/* The largest report fits the UART task and the complete reportable set fits
 * the product-sized cache, even when a write-only property is mixed in. */
static bool accept_report(void *context, const miot_property_t *v) {
  (void)context;
  return rvc_spec_report(v);
}

static bool ack(void *context, const char *bytes, size_t length) {
  assert(length == 3 && memcmp(bytes, "ok\r", 3) == 0);
  ++*(unsigned *)context;
  return true;
}

static void full_cache(void) {
  unsigned acks = 0;
  miot_protocol_t proto;
  const miot_callbacks_t callbacks = {.context = &acks, .write = ack, .validate = accept_report};
  miot_protocol_init(&proto, &callbacks, "000000000000", 0);
  static const char *lines[] = {
      "properties_changed 2 1 1 2 2 0 2 4 3 2 5 1 2 6 0 3 1 100 3 2 2 4 1 true 4 2 100"
      " 7 1 \"[]\" 9 1 5 9 2 2 9 3 4294967295 9 4 0 9 5 1 11 1 10 11 2 0 12 1 8 12 2 false"
      " 14 1 40 14 2 18000\r",
      "properties_changed 15 1 60 15 2 9000 16 1 true\r",
      "properties_changed 8 1 1 3 1 99 7 1 \"[1,2]\"\r",
  };
  for (size_t i = 0; i < COUNT(lines); ++i) {
    size_t n = strlen(lines[i]);
    assert(miot_protocol_feed(&proto, (const uint8_t *)lines[i], n, i + 1) == n);
    assert(acks == i + 1);
    assert(proto.cache_count == (!i ? MIOT_REPORT_MAX : MIOT_CACHE_MAX));
  }
  for (unsigned s = 1; s <= 16; ++s)
    for (unsigned p = 1; p <= 6; ++p)
      assert(!!miot_protocol_cached(&proto, s, p) == !!(rvc_spec_access(s, p) & RVC_SPEC_REPORT));
  assert(strcmp(miot_protocol_cached(&proto, 3, 1)->property.value, "99") == 0);
  assert(strcmp(miot_protocol_cached(&proto, 7, 1)->property.value, "\"[1,2]\"") == 0);
  puts("PASS 21 properties per report, 24 cached, updates at capacity, write-only excluded");
}

static bool validate_request(void *context, miot_operation_t op, const miot_property_t *v) {
  (void)context;
  return rvc_spec_request(op, v);
}

static bool sent_request(void *context, const char *line, size_t length) {
  (void)context;
  static const char expected[] = "down set_properties 8 1 0 2 6 3\r";
  assert(length == sizeof expected - 1 && !memcmp(line, expected, length));
  return true;
}

static void full_queue_readback(void) {
  const miot_callbacks_t cb = {.write = sent_request, .validate_request = validate_request};
  const miot_property_t pair[] = {{8, 1, "0"}, {2, 6, "3"}}, status = {2, 1, ""};
  const uint8_t poll[] = "get_down\r";
  for (unsigned expired = 0; expired <= MIOT_QUEUE_MAX; ++expired) {
    miot_protocol_t proto;
    miot_protocol_init(&proto, &cb, NULL, 0);
    assert(miot_protocol_enqueue(&proto, MIOT_SET, pair, COUNT(pair), 0));
    miot_protocol_feed(&proto, poll, sizeof poll - 1, 0);
    assert(proto.active && !proto.queue_count);
    for (unsigned i = 0; i < MIOT_QUEUE_MAX; ++i) {
      // The first group shares the SET deadline. The rest has one millisecond left.
      assert(miot_protocol_enqueue_tracked(&proto, MIOT_GET, &status, 1, i < expired ? 0 : 1, i + 1));
    }
    miot_protocol_tick(&proto, MIOT_RPC_MS);
    unsigned live = MIOT_QUEUE_MAX - expired;
    assert(proto.quarantine && proto.expired.count == 2 && proto.expired.siid[0] == 8);
    assert(proto.diagnostics.expired_requests == expired + 1);
    assert(proto.queue_count == live + (expired != 0));
    for (unsigned i = 0; i < proto.queue_count; ++i) {
      const miot_queued_t *r = &proto.queue[i];
      assert(r->operation == MIOT_GET && r->count == 1 && r->siid[0] == 2);
      if (i < live)
        assert(r->piid[0] == 1 && r->completion_id == expired + i + 1 && r->created_ms == 1);
      else
        assert(r->piid[0] == 6 && !r->completion_id && r->created_ms == MIOT_RPC_MS);
    }
  }
  puts("PASS full SET expiry queue keeps live requests in order and reclaims only expired slots for GET 2.6");
}

static void actions(void) {
  static const uint16_t ids[][2] = {{2,1}, {2,2}, {2,3}, {6,1}, {11,1}, {13,1}, {13,2}, {14,1}, {15,1}};
  for (size_t i = 0; i < COUNT(ids); ++i) {
    miot_property_t v = property(ids[i][0], ids[i][1], "");
    bool unsupported = v.siid == 2 && v.piid == 3;
    assert(rvc_spec_request(MIOT_ACTION, &v) == !unsupported);
    assert(v.siid == ids[i][0] && v.piid == ids[i][1]);
    strcpy(v.value, "1");
    assert(!rvc_spec_request(MIOT_ACTION, &v));
  }
  unsigned allowed = 0;
  for (unsigned s = 0; s <= 16; ++s)
    for (unsigned a = 0; a <= 6; ++a) {
      miot_property_t v = property(s, a, "");
      allowed += rvc_spec_request(MIOT_ACTION, &v);
    }
  assert(allowed == 8);
  puts("PASS 9 actions: 8 admissible, 2.a3 unsupported on 2.0.8, no alias");
}

static void events(void) {
  static const unsigned args[][2] = {{7,1}, {9,6}, {16,2}};
  static const char *bad[] = {"raw", "0", "null", "true", "[]", "{}", "\"unfinished", "\"bad\\q\"", "\"\"x"};
  assert(rvc_spec_event(7, 2, NULL, 0));
  assert(!rvc_spec_event(7, 3, NULL, 0));
  assert(!rvc_spec_event(2, 1, NULL, 0));
  for (size_t i = 0; i < COUNT(args); ++i) {
    uint16_t s = args[i][0], p = args[i][1];
    miot_property_t text = property(s, p, "\"{\\\"n\\\": 1}\"");
    assert(rvc_spec_event(s, 1, &text, 1));
    assert(!rvc_spec_event(s, 1, NULL, 1));
    assert(!rvc_spec_event(s, 1, &text, 0));
    assert(!rvc_spec_event(s, 1, &text, 2));
    assert(!rvc_spec_event(s, 2, &text, 1));
    assert(!rvc_spec_event(7, 2, &text, 1));
    assert(!rvc_spec_event(0x100 + s, 1, &text, 1));
    assert(rvc_spec_report(&text) == (s == 7));
    assert(!rvc_spec_request(MIOT_SET, &text));
    text.value[0] = 0;
    assert(!rvc_spec_request(MIOT_GET, &text));
    text = property(s, p + 1, "\"x\"");
    assert(!rvc_spec_event(s, 1, &text, 1));
    for (size_t j = 0; j < COUNT(bad); ++j) {
      text = property(s, p, bad[j]);
      assert(!rvc_spec_event(s, 1, &text, 1));
      assert(!rvc_spec_report(&text));
    }
    memset(text.value, '"', sizeof text.value);
    assert(!rvc_spec_event(s, 1, &text, 1));
  }
  puts("PASS 4 events: exact service, argument count, property and JSON strings");
}

int main(void) {
  inventory();
  full_cache();
  full_queue_readback();
  numeric_properties();
  actions();
  events();
  puts("MJSTG1 MIoT v1: 44 entries covered");
}
