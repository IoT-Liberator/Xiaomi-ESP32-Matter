#include "air_session.h"
#include "air_sources.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static char line[AIR_LINE];

static void exchange(uint32_t now, const char *request, const char *response) {
  assert(air_next(now, line, sizeof line));
  if (strcmp(line, request))
    fprintf(stderr, "got %s expected %s\n", line, request);
  assert(!strcmp(line, request));
  assert(!air_next(now, line, sizeof line));
  assert(air_result(response));
}

static void vectors(void) {
  FILE *file = fopen("tests/EXTERNAL_AIR_V1.tsv", "r");
  assert(file);
  char row[320];
  air_negotiate(128);
  assert(!air_next(0, line, sizeof line));
  air_negotiate(256);
  unsigned count = 0;
  while (fgets(row, sizeof row, file)) {
    char *request = strtok(row, "\t");
    char *reply = strtok(NULL, "\r\n");
    assert(request && reply);
    ++count;
    if (count == 2) {
      // Only the MCU-side negative vector sends this ordinary write.
      assert(!strcmp(request, "down set_properties 91 53 \"010000000100000000\""));
      assert(!strcmp(reply, "result 91 53 -4004"));
      exchange(0, "down air_get 91 58",
               "result 91 58 0 \"0000000000000000000000000000000000000000\"");
      continue;
    }
    if (count == 4) {
      exchange(0, "down air_get 91 58",
               "result 91 58 0 \"0100000001000000010000000000000000000000\"");
      air_bind(0, (1u << AIR_PM25) | (1u << AIR_TEMPERATURE) | (1u << AIR_HUMIDITY), "ALPSTUGA", 8);
      air_bind(1, (1u << AIR_PM25) | (1u << AIR_PM10), "4 Pro", 5);
      air_report(0, AIR_PM25, AIR_VALID, 34, 0, 60000);
      air_pair(1, 20, 80, 0, 30000);
      assert(air_participate(true));
    }
    if (count < 9) {
      exchange(0, request, reply);
      continue;
    }
    air_packet_t packet = {0};
    static const uint8_t transactions[] = {7, 7, 8, 8, 9, 10, 11, 12, 13};
    unsigned txn = transactions[count - 9];
    switch (count) {
    case 9:
      air_command(&packet, AIR_CONTROL, AIR_SELECT, 1);
      break;
    case 11:
      air_command(&packet, AIR_CONTROL, AIR_SELECT, 2 | (AIR_COARSE << 8));
      break;
    case 10:
    case 12:
      packet.property = AIR_EFFECTIVE;
      break;
    case 13:
    case 14:
      air_command(&packet, AIR_DISPLAY, count == 13, 0);
      break;
    case 15:
    case 16:
      air_command(&packet, AIR_CONTROL, AIR_REMOVE, 17 - count);
      break;
    case 17:
      air_command(&packet, AIR_CONTROL, AIR_CLOSE, 0);
      break;
    default:
      assert(false);
    }
    assert(air_encode(&packet, 1, txn, line, sizeof line));
    if (strcmp(line, request))
      fprintf(stderr, "got %s expected %s\n", line, request);
    assert(!strcmp(line, request));
    int status;
    air_page_t page;
    assert(air_decode(reply, packet.property, &status, &page) && !status);
    if (packet.property == AIR_EFFECTIVE) {
      assert(!air_read_page(reply, AIR_EFFECTIVE, 1, txn - 1, &page));
      assert(!air_read_page(reply, AIR_EFFECTIVE, 2, txn, &page));
      assert(air_read_page(reply, AIR_EFFECTIVE, 1, txn, &page));
      assert(page.value == (count == 10 ? 34 : 39) && page.id == (count == 10 ? 1 : 2));
    }
  }
  assert(count == 17);
  fclose(file);
}

static void invalid_frames(void) {
  air_page_t page;
  assert(!air_read_page("result 91 58 0 \"123\"", AIR_STATUS, 1, 1, &page));
  assert(!air_read_page("result 91 58 0 \"zz\"", AIR_STATUS, 1, 1, &page));
  assert(!air_read_page("result 91 58 -4004", AIR_STATUS, 1, 1, &page));
  assert(air_read_page("result 91 56 0 \"010000000200000001020006dc05\"", AIR_DEMAND, 1, 2, &page));
  assert(page.rpm == 1500 && page.channel == 6 && page.id == 2);
  assert(
      air_read_page("result 91 54 0 \"0100000002000000010001000101030022000000640000001027000041\"",
                    AIR_SOURCE, 1, 2, &page));
  assert(page.value == 34 && page.age == 100 && page.remaining == 10000 && !strcmp(page.name, "A"));
  assert(!air_read_page(
      "result 91 54 0 \"010000000200000001000100010103002200000064000000102700000d\"", AIR_SOURCE,
      1, 2, &page));
  char name[24];
  assert(air_name(name, "Ștefan\r\n", 9) == 7);
  assert(air_name(name, "\xc0\x80", 2) == 0);
  assert(air_name(name, "12345678901234567890123Ș", 25) == 23);
}
static void lifecycle(void) {
  air_unbind(0);
  air_unbind(1);
  air_restart();
  air_negotiate(256);
  exchange(0, "down get_properties 91 50", "result 91 50 0 \"010818303c3f01\"");
  exchange(0, "down air_get 91 58", "result 91 58 0 \"0100000006000000010100000000000000000000\"");
  exchange(0, "down air_set 91 53 \"020000000100000000\"", "result 91 53 0");
  assert(air_next(0, line, sizeof line));
  assert(!air_result("result 91 58 0 \"0100000001000000010000000000000000000000\""));
  assert(air_result("result 91 58 0 \"0200000001000000010000000000000000000000\""));
  air_participate(false);
  air_bind(7, AIR_ALL_CHANNELS, NULL, 0);
  air_report(7, AIR_PM25, AIR_VALID, 10, 1, 1000);
  air_report(7, AIR_PM1, AIR_NULL, 10, 1, 330000);
  air_report(7, AIR_HUMIDITY, AIR_VALID, 1100, 1, 330000);
  exchange(500, "down air_set 91 51 \"020000000200000001003f\"", "result 91 51 0");
  exchange(1001, "down air_set 91 52 \"020000000300000001000100e803000028050500000200\"",
           "result 91 52 0");
  exchange(1001, "down air_set 91 52 \"020000000400000001000100e803000028050500000020\"",
           "result 91 52 0");
  assert(!air_next(2000, line, sizeof line));
  assert(air_present(3, 7));
  air_unbind(7);
  air_bind(7, 1u << AIR_PM25, NULL, 0);
  exchange(2000, "down air_set 91 53 \"0200000005000000010100\"", "result 91 53 0");
  exchange(2000, "down air_set 91 51 \"0200000006000000020001\"", "result 91 51 0");
  assert(!air_next(2000, line, sizeof line));
  // Partial revocation retires the ID, preserving only PM2.5 and its original deadline.
  air_bind(7, (1u << AIR_PM25) | (1u << AIR_PM10), NULL, 0);
  exchange(2001, "down air_set 91 51 \"0200000007000000020005\"", "result 91 51 0");
  air_report(7, AIR_PM25, AIR_VALID, 20, 2001, 66000);
  exchange(2001, "down air_set 91 52 \"02000000080000000200010000000000d00101000100001400\"",
           "result 91 52 0");
  air_bind(7, 1u << AIR_PM25, NULL, 0);
  exchange(2101, "down air_set 91 53 \"0200000009000000010200\"", "result 91 53 0");
  exchange(2201, "down air_set 91 51 \"020000000a000000030001\"", "result 91 51 0");
  exchange(2301, "down air_set 91 52 \"020000000b000000030001002c010000a40001000100001400\"",
           "result 91 52 0");
  assert(air_participate(true) && air_present(1, 0));
  air_cancel_commands();
  assert(!air_next(2301, line, sizeof line));
  assert(air_present(2, 0));
  assert(air_next(2301, line, sizeof line));
  air_timeout();
  exchange(6301, "down air_get 91 58",
           "result 91 58 0 \"020000000c000000010000000000000000000000\"");
  assert(air_mode() == AIR_COOPERATIVE && !air_enabled());
  assert(!air_next(6301, line, sizeof line));
  assert(air_present(1, 0));
  exchange(6301, "down air_set 91 59 \"020000000d00000001\"", "result 91 59 -4004");
  assert(air_reprobe_needed());
  air_unbind(7);
  air_restart();
  air_negotiate(256);
  exchange(0, "down get_properties 91 50", "result 91 50 0 \"010818303c3f01\"");
  exchange(0, "down air_get 91 58", "result 91 58 0 \"020000000c000000010000000000000000000000\"");
  exchange(0, "down air_set 91 53 \"030000000100000000\"", "result 91 53 0");
  exchange(0, "down air_get 91 58", "result 91 58 0 \"0300000001000000010000000000000000000000\"");
  assert(air_participate(true));
  assert(air_next(1000, line, sizeof line));
  assert(air_participate(false)); // user opts out before the positive enable ACK arrives
  air_cancel_commands();
  assert(air_result("result 91 57 0"));
  air_restart();
  air_negotiate(256);
  exchange(0, "down get_properties 91 50", "result 91 50 0 \"010818303c3f01\"");
  exchange(0, "down air_get 91 58", "result 91 58 0 \"0300000002000000010100000000000000000000\"");
  exchange(0, "down air_set 91 53 \"040000000100000000\"", "result 91 53 0");
  exchange(0, "down air_get 91 58", "result 91 58 0 \"0400000001000000010000000000000000000000\"");
  assert(!air_next(2000, line, sizeof line) && !air_enabled());
  air_restart();
  air_negotiate(256);
  exchange(0, "down get_properties 91 50", "result 91 50 0 \"010818303c3f01\"");
  exchange(0, "down air_get 91 58", "result 91 58 0 \"ffffffff01000000010000000000000000000000\"");
  assert(!air_next(0, line, sizeof line));
}
int main(void) {
  vectors();
  invalid_frames();
  lifecycle();
  puts("Cooperative Auto: 17 UART vectors, freshness, identities and session recovery passed");
}
