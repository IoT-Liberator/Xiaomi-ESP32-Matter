/* Service 16 of docs/MIIO_EXTENSIONS.md on the ESP32, through the MIIO engine with a scripted MCU:
 * the probe against our MCU and against the stock one, the information read after arming, the
 * pairing code and its repetition after an MCU restart, the panel's commissioning request, the
 * curve requests, 91:30 and Identify (91:21). */
#include "air_session.h"
#include "mcu_link.h"
#include "miot_map_3h.h"
#include "miot_uart_ext.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static char wire[4096];
static bool output(void *ctx, const char *bytes, size_t n) {
  (void)ctx;
  assert(strlen(wire) + n < sizeof(wire));
  strncat(wire, bytes, n);
  return true;
}
static void expect(const char *s) {
  if (strcmp(wire, s))
    fprintf(stderr, "Expected [%s], received [%s]\n", s, wire);
  assert(!strcmp(wire, s));
  wire[0] = 0;
}
static uint32_t now = 1000;
static void mcu(const char *line) {
  now += 10;
  miot_uart_test_feed(line, now);
}
static void tick(uint32_t step) {
  now += step;
  miot_uart_test_tick(now);
}
/* The MCU polls and the ESP32 answers with `line`. */
static void poll_expect(const char *line) {
  tick(600);
  mcu("get_down\r");
  expect(line);
}
/* PM2.5 (3:6) as the MIIO engine cached it and as Xiaomi's clients get it (miot_map_get). */
static bool pm_cached(const char *raw) {
  miot_cache_entry_t entry;
  return miot_uart_cached(3, 6, &entry) && !strcmp(entry.property.value, raw);
}
static void pm_for_xiaomi(double number, const char *lexical) {
  miot_mb3_value_t value;
  assert(miot_map_get(3, 6, &value) && value.number == number && !strcmp(value.lexical, lexical));
}

static bool room = true;
static bool fabric_room(void) { return room; }

static void start(void) {
  wire[0] = 0;
  miot_uart_test_io(output, NULL);
  assert(miot_map_init());
  assert(miot_uart_start());
  mcu("get_down\r"); /* before the first pump: the network state, nothing queued yet */
  expect("down MIIO_net_change unprov\r");
  mcu("mcu_version 0100\r"); /* known: no version request on a later poll */
  expect("ok\r");
}

static void stock_mcu(void) {
  miot_ext_info_t info;
  start();
  assert(miot_uart_ext_state(NULL) == MIOT_EXT_UNKNOWN);
  poll_expect("down get_properties 91 1\r");
  assert(miot_uart_ext_state(NULL) == MIOT_EXT_PROBING);
  mcu("result 91 1 -4001\r");
  expect("ok\r");
  assert(miot_uart_ext_state(NULL) == MIOT_EXT_ABSENT);
  assert(!miot_uart_desynchronized());
  /* Nothing of service 91 from now on: no information, no pairing code, no curve request. */
  miot_uart_ext_pairing("MT:Y.K9042C00KA0648G00", "34970112332", 600);
  poll_expect("down none\r");
  assert(!miot_uart_ext_request(MIOT_GET, &(miot_property_t){.siid = 91, .piid = 30}, 1, 1));
  mcu("event_occured 91 1\r");
  expect("error\r");
  miot_uart_ext_info(&info);
  assert(!info.caps && !info.has_image);
  /* PM2.5 keeps the stock range 0-600 on a stock MCU. */
  mcu("properties_changed 3 6 450\r");
  expect("ok\r");
  assert(pm_cached("450"));
  mcu("properties_changed 3 6 700\r"); /* out of range: that value dropped, the line taken */
  assert(!strcmp(wire, "ok\r") && !miot_uart_desynchronized());
  wire[0] = 0;
  assert(pm_cached("450"));
  pm_for_xiaomi(450, "450");
  /* An older STM32 build still offers mlink: refused, and it stays on MIIO. */
  mcu("mlink 0 5\r");
  expect("error\r");
  assert(!miot_uart_desynchronized());
}

/* After an update the bootloader erases and copies for longer than a request waits, and says
 * nothing: the probe expires in the queue. That is no answer to it. */
static void silent_then_our_mcu(void) {
  start();
  for (int i = 0; i < 100; ++i) {
    tick(100);
    assert(miot_uart_ext_state(NULL) != MIOT_EXT_ABSENT);
  }
  expect("");
  /* The image starts and is asked, without a word before its first poll. */
  poll_expect("down get_properties 91 1\r");
  mcu("result 91 1 0 1\r");
  expect("ok\r");
  assert(miot_uart_ext_state(NULL) == MIOT_EXT_ARMED);
}

/* An MCU that was asked and does not answer is one without service 91. */
static void asked_without_an_answer(void) {
  start();
  poll_expect("down get_properties 91 1\r");
  tick(3900);
  assert(miot_uart_ext_state(NULL) == MIOT_EXT_PROBING);
  tick(200);
  assert(miot_uart_ext_state(NULL) == MIOT_EXT_ABSENT);
}

static void our_mcu(void) {
  miot_ext_info_t info;
  miot_ext_result_t result;
  autocurve_report_t curve;
  uint32_t generation;
  miot_property_t set_curve = {.siid = 91, .piid = 31, .value = "\"0,3,100,0,5\""};
  start();
  miot_uart_ext_set_fabric_room(fabric_room);
  /* A window is already open when the MCU is found: the code goes out after the information. */
  miot_uart_ext_pairing("MT:Y.K9042C00KA0648G00", "34970112332", 600);
  mcu("event_occured 91 1\r"); /* not armed yet */
  expect("error\r");
  poll_expect("down get_properties 91 1\r");
  mcu("result 91 1 0 1\r");
  expect("ok\r");
  assert(miot_uart_ext_state(&generation) == MIOT_EXT_ARMED && generation == 1);
  poll_expect("down get_properties 91 2 91 3 91 4 91 5 91 6 91 10 91 11 91 13\r");
  mcu("result 91 2 0 23 91 3 0 4 91 4 0 \"65536,0a1b2c3d\" 91 5 0 \"0.2.0+0000beef\" "
      "91 6 0 \"0123456789abcdef01234567\" 91 10 0 7 91 11 -4004 91 13 0 "
      "\"00010002000300040005\"\r");
  expect("ok\r");
  poll_expect("down get_properties 91 12 91 14\r");
  mcu("result 91 12 0 645 91 14 0 \"H42\"\r");
  expect("ok\r");
  miot_uart_ext_info(&info);
  assert(info.read && info.caps == 23 && info.has_faults && info.faults == 4);
  assert(info.has_image && info.image_len == 65536 && info.image_crc32 == 0x0a1b2c3du);
  assert(!strcmp(info.version, "0.2.0+0000beef") && !strcmp(info.serial, "00010002000300040005"));
  assert(!strcmp(info.uid, "0123456789abcdef01234567"));
  assert(info.has_pm1 && info.pm1 == 7 && !info.has_pm10);
  assert(!strcmp(info.sensor, "H42") && info.sensor_fan == 645);
  {
    /* 91:3 drives the sensor readings: PmSensor (bit 2) hides PM2.5, then ThSensor (bit 3) hides
     * temperature and humidity, although 2:1 says nothing. */
    purifier_snapshot_t snap;
    mcu("properties_changed 3 6 12 3 7 40 3 8 21.5\r");
    expect("ok\r");
    mcu_link_snapshot(&snap);
    assert(!snap.pm25.valid && snap.temperature.valid && snap.humidity.valid);
    mcu("properties_changed 91 3 8\r");
    expect("ok\r");
    mcu_link_snapshot(&snap);
    assert(snap.pm25.valid && !snap.temperature.valid && !snap.humidity.valid);
    mcu("properties_changed 91 3 0\r");
    expect("ok\r");
    mcu_link_snapshot(&snap);
    assert(snap.pm25.valid && snap.temperature.valid && snap.humidity.valid);
  }
  /* 600 s less the time spent (a few seconds here), rounded up. */
  poll_expect("down set_properties 91 20 \"599,34970112332,MT:Y.K9042C00KA0648G00\"\r");
  mcu("result 91 20 0\r");
  expect("ok\r");
  poll_expect("down none\r");

  /* Armed: PM2.5 up to PURIFIER_PM_MAX (1000) for Matter; Xiaomi's clients still get 0-600. */
  mcu("properties_changed 3 6 950\r");
  expect("ok\r");
  assert(pm_cached("950"));
  pm_for_xiaomi(600, "600");
  {
    miot_cache_entry_t entry;
    miot_mb3_value_t value;
    assert(miot_uart_cached(3, 6, &entry) && miot_map_decode_cached(&entry, &value) &&
           value.number == 950);
  }
  mcu("properties_changed 3 6 1001\r"); /* out of range: dropped, the line taken */
  assert(!strcmp(wire, "ok\r") && !miot_uart_desynchronized());
  wire[0] = 0;
  assert(pm_cached("950"));
  mcu("properties_changed 3 6 320\r");
  expect("ok\r");
  pm_for_xiaomi(320, "320");

  /* The panel asks for a window: admitted once, refused without a controller slot. */
  mcu("event_occured 91 1\r");
  expect("ok\r");
  mcu("event_occured 91 1\r"); /* one at a time */
  expect("error\r");
  miot_uart_test_time(now += 300);
  assert(miot_uart_take_lifecycle() == MIOT_LIFE_COMMISSION);
  miot_uart_lifecycle_finished();

  /* A curve request: its result comes back under its tag, 91:30 parsed from a report. */
  assert(miot_uart_ext_request(MIOT_SET, &set_curve, 1, 77));
  poll_expect("down set_properties 91 31 \"0,3,100,0,5\"\r");
  mcu("result 91 31 -4006\r");
  expect("ok\r");
  assert(miot_uart_ext_take_result(&result) && result.tag == 77 &&
         result.outcome == MIOT_REJECTED && result.code == MIOT_EXT_STALE);
  assert(!miot_uart_ext_take_result(&result));
  mcu("properties_changed 91 30 \"1,0,8,1,1,3,100,0,5,1,100,-20,5,-,640,640\"\r");
  expect("ok\r");
  assert(miot_uart_ext_take_curve(&curve) && !miot_uart_ext_take_curve(&curve));
  assert(curve.power && curve.mode == 0 && curve.mode_gen == 8 && curve.last_mode_cause == 1 &&
         curve.curve_active && curve.set[0].rev == 3 && curve.set[0].params.gamma_x100 == 100 &&
         curve.set[1].params.offset == -20 && curve.set[1].params.cap == 5 && !curve.avg_valid &&
         curve.curve_target == 640 && curve.ramp_cmd == 640);
  mcu("properties_changed 91 30 \"1,0,8,1,1,3,100,0,5,1,100,0,5,123,640\"\r");
  expect("ok\r"); /* a malformed value is not taken */
  assert(!miot_uart_ext_take_curve(&curve));

  /* The MCU restarts: asked again, then the code again with the time left. */
  mcu("model zhimi.airpurifier.mb3\r");
  expect("ok\r");
  assert(miot_uart_ext_state(NULL) == MIOT_EXT_UNKNOWN);
  poll_expect("down get_properties 91 1\r");
  mcu("result 91 1 0 1\r");
  expect("ok\r");
  assert(miot_uart_ext_state(&generation) == MIOT_EXT_ARMED && generation == 3);
  poll_expect("down get_properties 91 2 91 3 91 4 91 5 91 6 91 10 91 11 91 13\r");
  mcu("result 91 2 0 1 91 3 0 0 91 4 0 \"65536,0a1b2c3d\" 91 5 0 \"0.2.0+0000beef\" "
      "91 6 0 \"0123456789abcdef01234567\" 91 10 -4004 91 11 -4004 91 13 -4004\r");
  expect("ok\r");
  poll_expect("down get_properties 91 12 91 14\r");
  mcu("result 91 12 0 645 91 14 0 \"H42\"\r");
  expect("ok\r");
  tick(600);
  mcu("get_down\r");
  assert(!strncmp(wire, "down set_properties 91 20 \"59", 29) &&
         strstr(wire, ",34970112332,MT:Y.K9042C00KA0648G00\"\r"));
  wire[0] = 0;
  mcu("result 91 20 0\r");
  expect("ok\r");
  /* An admin's window replaces it: this MCU (capabilities 1) has no timer, so the code it
   * shows is hidden and nothing else is sent. */
  miot_uart_ext_pairing(NULL, NULL, 900);
  poll_expect("down set_properties 91 20 \"\"\r");
  mcu("result 91 20 0\r");
  expect("ok\r");
  poll_expect("down none\r");
  /* The window closes: nothing left to hide. */
  miot_uart_ext_pairing(NULL, NULL, 0);
  poll_expect("down none\r");
  /* An MCU with the timer (capabilities 33), after it restarts: the time alone, then hidden
   * once. */
  mcu("model zhimi.airpurifier.mb3\r");
  expect("ok\r");
  poll_expect("down get_properties 91 1\r");
  mcu("result 91 1 0 1\r");
  expect("ok\r");
  poll_expect("down get_properties 91 2 91 3 91 4 91 5 91 6 91 10 91 11 91 13\r");
  mcu("result 91 2 0 33 91 3 0 0 91 4 0 \"65536,0a1b2c3d\" 91 5 0 \"0.2.0+0000beef\" "
      "91 6 0 \"0123456789abcdef01234567\" 91 10 -4004 91 11 -4004 91 13 -4004\r");
  expect("ok\r");
  poll_expect("down get_properties 91 12 91 14\r");
  mcu("result 91 12 0 645 91 14 0 \"H42\"\r");
  expect("ok\r");
  miot_uart_ext_pairing(NULL, NULL, 900);
  poll_expect("down set_properties 91 20 \"900\"\r");
  mcu("result 91 20 0\r");
  expect("ok\r");
  poll_expect("down none\r");
  miot_uart_ext_pairing(NULL, NULL, 0);
  poll_expect("down set_properties 91 20 \"\"\r");
  mcu("result 91 20 0\r");
  expect("ok\r");
  poll_expect("down none\r");
  room = false;
  mcu("event_occured 91 1\r");
  expect("error\r");
}

/* Arms an MCU of ours that reports capabilities `caps`. */
static void arm(const char *caps) {
  char line[256];
  poll_expect("down get_properties 91 1\r");
  mcu("result 91 1 0 1\r");
  expect("ok\r");
  poll_expect("down get_properties 91 2 91 3 91 4 91 5 91 6 91 10 91 11 91 13\r");
  snprintf(line, sizeof line,
           "result 91 2 0 %s 91 3 0 0 91 4 0 \"65536,0a1b2c3d\" 91 5 0 \"0.2.0+0000beef\" "
           "91 6 0 \"0123456789abcdef01234567\" 91 10 -4004 91 11 -4004 91 13 -4004\r",
           caps);
  mcu(line);
  expect("ok\r");
  poll_expect("down get_properties 91 12 91 14\r");
  mcu("result 91 12 0 645 91 14 0 \"H42\"\r");
  expect("ok\r");
}

static void identify(void) {
  start();
  /* Asked before the MCU is armed: what is left of it is sent once its capabilities say it has
   * Identify (64), the arming having taken about 1.3 s. */
  miot_uart_ext_identify(30);
  arm("97"); /* pairing, window timer and identify, as the MCU of 9399192 reports */
  poll_expect("down set_properties 91 21 29\r");
  mcu("result 91 21 0\r");
  expect("ok\r");
  poll_expect("down none\r");
  /* Stopped, then restarted with more than 600 s: clamped. */
  miot_uart_ext_identify(0);
  poll_expect("down set_properties 91 21 0\r");
  mcu("result 91 21 0\r");
  expect("ok\r");
  miot_uart_ext_identify(700);
  poll_expect("down set_properties 91 21 600\r");
  mcu("result 91 21 0\r");
  expect("ok\r");
  /* The MCU restarts and stops it: what is left goes out again after the new arming. */
  mcu("model zhimi.airpurifier.mb3\r");
  expect("ok\r");
  arm("65");
  tick(600);
  mcu("get_down\r");
  assert(!strncmp(wire, "down set_properties 91 21 59", 28) && wire[29] == '\r');
  wire[0] = 0;
  /* Refused: not sent again. */
  mcu("result 91 21 -4005\r");
  expect("ok\r");
  poll_expect("down none\r");
  /* Over before the MCU came back: nothing to send. */
  miot_uart_ext_identify(1);
  mcu("model zhimi.airpurifier.mb3\r");
  expect("ok\r");
  tick(1000);
  arm("65");
  poll_expect("down none\r");
  /* An MCU without it (pairing and window timer, 33) hears nothing. */
  mcu("model zhimi.airpurifier.mb3\r");
  expect("ok\r");
  arm("33");
  miot_uart_ext_identify(10);
  poll_expect("down none\r");
}

static void parse(void) {
  autocurve_report_t r;
  assert(miot_ext_parse_curve("\"0,3,65535,255,0,65535,200,-20,5,0,60,40,0,10000,0,0\"", &r));
  assert(!r.power && r.mode == 3 && r.mode_gen == 65535 && r.avg_valid && r.avg_x10 == 10000);
  assert(!miot_ext_parse_curve("\"0,4,1,0,0,1,100,0,5,1,100,0,5,-,0,0\"", &r));     /* mode */
  assert(!miot_ext_parse_curve("\"0,0,65536,0,0,1,100,0,5,1,100,0,5,-,0,0\"", &r)); /* gen */
  assert(!miot_ext_parse_curve("\"0,0,1,0,0,1,100,0,5,1,100,0,5,-,0,0,0\"", &r));   /* 17 fields */
  assert(!miot_ext_parse_curve("0,0,1,0,0,1,100,0,5,1,100,0,5,-,0,0", &r));         /* unquoted */
  assert(!miot_ext_parse_curve("\"0,0,1,0,0,-,100,0,5,1,100,0,5,-,0,0\"", &r));     /* rev absent */
  assert(!miot_ext_pairing("MT:A", "123", 600, 0));
  assert(!miot_ext_pairing("MT:A,B", "34970112332", 600, 0));
  assert(!miot_ext_pairing("MT:A", "34970112332", 0, 0));
  assert(!miot_ext_pairing("MT:A", "34970112332", 901, 0));
  assert(miot_ext_pairing("MT:A", "349701123320000000000", 900, 0));
}

static void accepted(const char *line) {
  mcu(line);
  expect("ok\r");
}
static void private_air(void) {
  start();
  for (uint16_t id = 50; id <= 59; ++id) {
    miot_property_t v = {91, id, "\"00\""};
    for (int op = MIOT_GET; op <= MIOT_ACTION; ++op) {
      assert(miot_map_refusal(op, &v) == -4004);
      assert(!miot_uart_request(op, &v, 1));
    }
  }
  poll_expect("down get_properties 91 1\r");
  accepted("result 91 1 0 1\r");
  poll_expect("down get_properties 91 2 91 3 91 4 91 5 91 6 91 10 91 11 91 13\r");
  accepted("result 91 2 0 33121 91 3 0 0 91 4 -4004 91 5 -4004 91 6 -4004 "
           "91 10 -4004 91 11 -4004 91 13 -4004\r");
  poll_expect("down get_properties 91 50\r");
  accepted("result 91 50 0 \"010818303c3f01\"\r");
  poll_expect("down get_properties 91 12 91 14\r");
  accepted("result 91 12 -4004 91 14 0 \"H43\"\r");
  poll_expect("down air_get 91 58\r");
  accepted("result 91 58 0 \"0000000000000000000000000000000000000000\"\r");
  poll_expect("down air_set 91 53 \"010000000100000000\"\r");
  accepted("result 91 53 0\r");
  poll_expect("down air_get 91 58\r");
  accepted("result 91 58 0 \"0100000001000000010000000000000000000000\"\r");
  assert(air_bridge_mode() == AIR_COOPERATIVE && !air_bridge_enabled());
  miot_cache_entry_t e;
  accepted("properties_changed 91 58 \"0100000002000000\"\r");
  assert(!miot_uart_cached(91, 58, &e) && !miot_uart_cached(91, 50, &e));
  assert(!miot_uart_ext_request(MIOT_GET, &(miot_property_t){91, 54, ""}, 1, 99));

  air_bridge_bind(0, 1, "A\r\nB", 4);
  air_bridge_report(0, 0, AIR_VALID, 34, now, 66000);
  assert(air_bridge_participate(true));
  poll_expect("down air_set 91 51 \"01000000020000000100014142\"\r");
  accepted("result 91 51 0\r");
  assert(miot_uart_ext_request(MIOT_GET, &(miot_property_t){91, 40, ""}, 1, 21));
  poll_expect("down get_properties 91 40\r");
  accepted("result 91 40 -4004\r");
  poll_expect("down air_set 91 52 \"0100000003000000010001003a07000096fa00000100002200\"\r");
  tick(MIOT_RPC_MS);
  poll_expect("down air_get 91 58\r");
  mcu("result 91 52 0\r");
  expect("error\r");
  accepted("result 91 58 0 \"0100000003000000010000000000000000000000\"\r");
  poll_expect("down air_set 91 57 \"010000000400000001\"\r");
  accepted("result 91 57 0\r");
  assert(air_bridge_enabled());
  assert(air_bridge_present(3, 0));
  air_bridge_report(0, 0, AIR_VALID, 42, now, 330000);
  air_bridge_unbind(0);
  assert(!air_bridge_present(3, 0));
  poll_expect("down air_set 91 53 \"0100000005000000010100\"\r");
  accepted("result 91 53 0\r");
  poll_expect("down none\r");
  assert(air_bridge_participate(false));
  poll_expect("down air_set 91 57 \"010000000600000000\"\r");
  accepted("result 91 57 0\r");
  assert(!air_bridge_enabled());

  // A PM-only binding can survive a temporary legacy companion. Do not
  // replay an earlier measurement if it was invalidated while in legacy mode.
  air_bridge_bind(0, 1, "A", 1);
  air_bridge_report(0, 0, AIR_VALID, 42, now, 66000);
  air_negotiate(0);
  assert(air_bridge_mode() == AIR_LOCAL_ONLY);
  air_bridge_report(0, 0, AIR_INVALID, 0, now, 66000);
  poll_expect("down none\r");
  air_negotiate(256);
  poll_expect("down get_properties 91 50\r");
  accepted("result 91 50 0 \"010818303c3f01\"\r");
  poll_expect("down air_get 91 58\r");
  accepted("result 91 58 0 \"0100000006000000010000000000000000000000\"\r");
  poll_expect("down air_set 91 53 \"020000000100000000\"\r");
  accepted("result 91 53 0\r");
  poll_expect("down air_get 91 58\r");
  accepted("result 91 58 0 \"0200000001000000010000000000000000000000\"\r");
  poll_expect("down air_set 91 51 \"020000000200000001000141\"\r");
  accepted("result 91 51 0\r");
  poll_expect("down air_set 91 52 \"020000000300000001000100e0100000f0f00000000001\"\r");
  accepted("result 91 52 0\r");
  air_bridge_unbind(0);
  assert(miot_uart_begin_maintenance());
  assert(!air_bridge_present(1, 0));
  poll_expect("down MIIO_net_change updating\r");
  miot_uart_maintenance_blocked(false);
  assert(air_bridge_mode() == AIR_PENDING);
}

int main(void) {
  private_air();
  stock_mcu();
  silent_then_our_mcu();
  asked_without_an_answer();
  our_mcu();
  identify();
  parse();
  puts("MIIO extension tests passed");
}
