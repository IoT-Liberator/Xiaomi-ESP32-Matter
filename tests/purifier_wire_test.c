/* Independent wire examples from Xiaomi-STM32-Embassy/docs/MIIO_PARITY.md.
 * Exercise the real protocol, UART wrapper, cache and presentation boundary. */
#include "mcu_link.h"
#include "miot_uart_ext.h"
#include "purifier_model.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t now;
static char reply[MIOT_LINE_MAX + 2];

static bool receive(void *context, const char *bytes, size_t n) {
  (void)context;
  assert(!reply[0] && n < sizeof reply && bytes[n - 1] == '\r');
  memcpy(reply, bytes, n - 1);
  reply[n - 1] = 0;
  return true;
}

static void exchange(const char *line, const char *expected) {
  char input[MIOT_LINE_MAX + 2];
  assert(strlen(line) <= MIOT_LINE_MAX);
  snprintf(input, sizeof input, "%s\r", line);
  reply[0] = 0;
  miot_uart_test_feed(input, now);
  if (strcmp(reply, expected))
    fprintf(stderr, "%s received [%s] expected [%s]\n", line, reply, expected);
  assert(!strcmp(reply, expected));
}

static void down(const char *expected, const char *response) {
  now += 600;
  exchange("get_down", expected);
  if (response)
    exchange(response, "ok");
}

static void identify(void) {
  miot_uart_test_io(receive, NULL);
  assert(mcu_link_init() && mcu_link_start());
  exchange("model zhimi.airpurifier.mb3", "error");
#if PURIFIER_UNIFIED
  /* A controller of another model is not talked to as this one, and is remembered. */
  assert(purifier_contradicted() == PURIFIER_ID_MB3);
#endif
#if (TEST_ID == PURIFIER_ID_MEB1)
  exchange("echo off", "ok");
  exchange("echo on", "error");
  exchange("model zhimi.airp.meb1", "ok");
#elif (TEST_ID == PURIFIER_ID_MB5)
  exchange("model zhimi.airp.mb5", "ok");
#elif (TEST_ID == PURIFIER_ID_VB4)
  exchange("model zhimi.airp.vb4", "ok");
#else
  exchange("model zhimi.airpurifier.za1", "ok");
#endif
#if PURIFIER_UNIFIED
  assert(purifier_contradicted() == PURIFIER_ID_UNKNOWN);
#endif
  exchange("model", MIOT_PRODUCT_MODEL);
  exchange("mcu_version 0900", "ok");
#if (TEST_ID == PURIFIER_ID_MEB1)
  exchange("ble_config set 7979 0900", "ok");
#elif (TEST_ID == PURIFIER_ID_MB5)
  exchange("ble_config set 5318 0900", "ok");
#elif (TEST_ID == PURIFIER_ID_VB4)
  exchange("ble_config set 4589 0900", "ok");
#endif
  uint16_t ble, version;
  miot_uart_ble_config(&ble, &version);
  /* The original Elite, 4 and 4 Pro firmware waits for ok before it polls. */
  exchange("set_mcu_auto_ota on", PURIFIER_MODERN ? "ok" : "error");
  assert(ble == PURIFIER_BLE_PID && version == (ble ? 900 : 0));
  down("down MIIO_net_change unprov", NULL);
  mcu_link_start_heartbeat();
  now += 61000;
  down("down none", NULL); // no 3H heartbeat
  miot_uart_test_tick(now);
  down("down get_properties 91 1", "result 91 1 0 1");
  assert(miot_uart_ext_state(NULL) == MIOT_EXT_ARMED);
  miot_uart_test_tick(now);
  down("down get_properties 91 2 91 3 91 4 91 5 91 6 91 10 91 11 91 13",
       "result 91 2 0 97 91 3 0 0 91 4 -4004 91 5 0 \"0.9.0+00000000\" 91 6 -4004 91 10 -4004 "
       "91 11 -4004 91 13 -4004");
  miot_ext_info_t info;
  miot_uart_ext_info(&info);
  assert(info.caps == 97 && !info.has_image);
  assert(strcmp(info.version, "0.9.0+00000000") == 0);
  /* What did not fit: the sensor's fan and kind. An MCU without them says so, once a refresh. */
  assert(!info.sensor[0] && info.sensor_fan == -1);
  miot_uart_test_tick(now);
  down("down get_properties 91 12 91 14", "result 91 12 -4004 91 14 0 \"H44\"");
  miot_uart_ext_info(&info);
  assert(!strcmp(info.sensor, "H44") && info.sensor_fan == -1);
}

static void core(void) {
  assert(mcu_link_poll());
#if (TEST_ID == PURIFIER_ID_ZA1)
  down("down get_properties 2 1 2 5 10 10 3 6 3 7 3 8 2 2",
       "result 2 1 0 true 2 5 0 2 10 10 0 14 3 6 0 600 3 7 0 43 3 8 0 20.5 2 2 0 0");
#else
#if (TEST_ID == PURIFIER_ID_MEB1)
  down("down get_properties 2 1 2 4 14 1 3 4 3 1 3 7 2 2 2 5",
       "result 2 1 0 true 2 4 0 2 14 1 0 14 3 4 0 999 3 1 0 43 3 7 0 20.5 2 2 0 0 2 5 0 1");
#else
  down("down get_properties 2 1 2 4 9 5 3 4 3 1 3 7 2 2 2 5",
       "result 2 1 0 true 2 4 0 2 9 5 0 11 3 4 0 999 3 1 0 43 3 7 0 20.5 2 2 0 0 2 5 0 1");
#endif
#endif
  assert(mcu_link_readback_healthy() && mcu_link_power_readback_ready());
}

static void polling(void) {
  assert(!mcu_link_readback_healthy());
  core();
  core();
  assert(mcu_link_poll());
#if (TEST_ID == PURIFIER_ID_ZA1)
  down("down get_properties 7 1 6 1 10 11 5 1 16 1",
       "result 7 1 0 true 6 1 0 0 10 11 0 1100 5 1 0 true 16 1 0 1");
#elif (TEST_ID == PURIFIER_ID_MEB1)
  down("down get_properties 8 1 13 2 9 1 6 1 15 1",
       "result 8 1 0 true 13 2 0 2 9 1 0 1100 6 1 0 true 15 1 0 1");
#else
  down("down get_properties 8 1 13 2 9 1 6 1 14 1 9 4 9 6",
       "result 8 1 0 true 13 2 0 2 9 1 0 1100 6 1 0 true 14 1 0 1 9 4 0 1300 9 6 0 true");
#endif
  core();
  core();
  assert(mcu_link_poll());
#if (TEST_ID == PURIFIER_ID_ZA1)
  down("down get_properties 3 1 15 13 4 3 4 5",
       "result 3 1 0 360 15 13 0 true 4 3 0 79 4 5 0 1517");
#elif (TEST_ID == PURIFIER_ID_MEB1)
  down("down get_properties 2 6 2 7 3 8 3 9 4 1 4 3",
       "result 2 6 0 true 2 7 0 false 3 8 0 99 3 9 0 4 4 1 0 79 4 3 0 1517");
#elif (TEST_ID == PURIFIER_ID_MB5)
  down("down get_properties 2 6 9 9 4 1 4 3 4 4",
       "result 2 6 0 true 9 9 0 1 4 1 0 79 4 3 0 1517 4 4 0 228");
#else
  down("down get_properties 2 6 3 8 3 9 9 9 4 1 4 3 4 4 15 1",
       "result 2 6 0 true 3 8 0 99 3 9 0 4 9 9 0 1 4 1 0 79 4 3 0 1517 4 4 0 228 15 1 0 11");
#endif
  purifier_snapshot_t s;
  mcu_link_snapshot(&s);
  assert(s.power.valid && s.power.value == 1 && s.mode.valid && s.mode.value == 2);
  assert(s.fault.valid && s.fault.value == 0 && s.preset.valid == PURIFIER_HAS_MANUAL);
  assert(s.temperature.valid && s.temperature.value == 20.5);
  assert(s.humidity.valid && s.humidity.value == 43);
  assert(s.pm25.valid && s.pm25.value == (PURIFIER_MODERN ? 999 : 600));
  assert(s.favorite.valid && s.favorite.value == PURIFIER_LEVELS - 1);
  assert(s.brightness.valid && s.brightness.value == 0 && s.child_lock.value == 1);
  assert(s.rpm.valid && s.rpm.value == 1100 && s.door_open == (PURIFIER_LEVELS == 12));
  assert(s.filter_life.valid && s.filter_life.value == 79);
  assert(s.filter_hours.valid && s.filter_hours.value == 1517);
  miot_mb3_value_t value;
#if TEST_ID <= PURIFIER_ID_VB4
  assert(mcu_link_get(13, 2, &value) && value.number == 2);
  assert(mcu_link_get(3, 4, &value) && value.number == 999);
#else
  assert(mcu_link_get(6, 1, &value) && value.number == 0);
  assert(mcu_link_get(3, 1, &value) && value.number == 360);
#endif
}

static void product_fields(void) {
  /* Reject out-of-range values independently, retaining the previous good
   * item in a mixed report. Never reinterpret coarse or gas as PM2.5. */
  miot_mb3_value_t value;
#if (TEST_ID == PURIFIER_ID_ZA1)
  exchange("properties_changed 3 1 400 3 6 601 10 11 3001 15 13 false", "ok");
  assert(mcu_link_get(3, 1, &value) && value.number == 400);
  assert(mcu_link_get(3, 6, &value) && value.number == 600);
  assert(mcu_link_get(10, 11, &value) && value.number == 1100);
  assert(!miot_map_set(3, 1, "1") && !miot_map_set(16, 1, "0"));
  assert(miot_map_set(15, 13, "true"));
  down("down set_properties 15 13 true", "result 15 13 0");
#else
  exchange("properties_changed 3 7 110.0 3 4 1000 2 6 true", "ok");
  assert(mcu_link_get(3, 7, &value) && value.number == 20.5);
  assert(mcu_link_get(3, 4, &value) && value.number == 1000);
  assert(mcu_link_get(2, 6, &value) && value.number == 1);
  assert(!miot_map_set(2, 6, "1"));
#if (TEST_ID == PURIFIER_ID_MEB1) || (TEST_ID == PURIFIER_ID_VB4)
  assert(mcu_link_get(3, 8, &value) && value.number == 99);
  assert(!miot_map_set(3, 8, "1"));
#endif
#if (TEST_ID == PURIFIER_ID_MEB1)
  assert(miot_map_set(2, 7, "true"));
  down("down set_properties 2 7 true", "result 2 7 0");
#else
  assert(!miot_map_set(2, 7, "true") && !miot_map_set(9, 9, "4"));
  assert(miot_map_set(9, 9, "2"));
  down("down set_properties 9 9 2", "result 9 9 0");
#if (TEST_ID == PURIFIER_ID_VB4)
  assert(!miot_map_set(15, 1, "12") && miot_map_set(15, 1, "0"));
  down("down set_properties 15 1 0", "result 15 1 0");
  /* An ordinary 4 Pro report can contain twenty entries including the aliases. */
  exchange("properties_changed 2 1 true 2 2 0 2 4 2 2 5 2 3 1 42 3 4 30 3 7 21.3 6 1 true "
           "8 1 false 9 1 1300 13 2 2 9 4 1300 9 5 0 9 6 false 9 9 2 15 1 0 2 6 true "
           "14 1 1 3 8 25 3 9 3",
           "ok");
  assert(mcu_link_get(9, 5, &value) && value.number == 0);
  assert(mcu_link_get(3, 9, &value) && value.number == 3);
#else
  assert(!miot_map_set(15, 1, "1"));
#endif
#endif
#endif
}

static void requests(void) {
  assert(!mcu_link_set_favorite_level(PURIFIER_LEVELS));
  assert(!mcu_link_set_speed(PURIFIER_LEVELS + 1));
  assert(!mcu_link_set_mode(4) && !mcu_link_set_brightness(3));
  assert(mcu_link_refusal(MIOT_GET, &(miot_property_t){13, 9, ""}) == -4001);
  assert(mcu_link_refusal(MIOT_SET, &(miot_property_t){2, 2, "1"}) == -4002);
  assert(mcu_link_refusal(MIOT_SET, &(miot_property_t){2, 1, "1"}) == -4005);
  assert(mcu_link_refusal(MIOT_ACTION, &(miot_property_t){8, 1, ""}) == -4003);
  /* Filter reset is an action of 4 and 4 Pro alone. */
  assert(mcu_link_refusal(MIOT_ACTION, &(miot_property_t){4, 1, ""}) ==
         (PURIFIER_LEVELS == 12 ? 0 : -4003));
  /* Used filter hours have three addresses, statistics two. */
  const int32_t modern = PURIFIER_MODERN ? 0 : -4003, smartmi = PURIFIER_MODERN ? -4001 : 0;
  assert(mcu_link_refusal(MIOT_SET, &(miot_property_t){10, 1, "0"}) == modern);
  assert(mcu_link_refusal(MIOT_SET, &(miot_property_t){9, 2, "0"}) == (PURIFIER_MEB1 ? -4003 : 0));
  assert(mcu_link_refusal(MIOT_GET, &(miot_property_t){13, 1, ""}) == smartmi);
  assert(mcu_link_refusal(MIOT_GET, &(miot_property_t){11, 1, ""}) ==
         (PURIFIER_LEVELS == 12 ? 0 : -4001));
  assert(mcu_link_refusal(MIOT_SET, &(miot_property_t){PURIFIER_MODERN ? 9 : 15,
                                                       PURIFIER_MODERN ? 8 : 6, "1"}) == -4002);
  assert(mcu_link_set_brightness(2));
#if (TEST_ID == PURIFIER_ID_ZA1)
  down("down set_properties 6 1 2", "result 6 1 0");
  assert(!mcu_link_set_mode(3) && !mcu_link_set_power_mode(true, 3));
  assert(!mcu_link_request_tracked(MIOT_ACTION, &(miot_property_t){2, 1, ""}, 1));
  exchange("event_occured 8 1", "ok");
  exchange("event_occured 9 3", "error");
#else
  down("down set_properties 13 2 0", "result 13 2 0");
  assert(mcu_link_set_power_mode(true, 3));
  down("down set_properties 2 1 true 2 4 3", "result 2 1 0 2 4 0");
  uint32_t t = mcu_link_request_tracked(MIOT_ACTION, &(miot_property_t){9, 2, ""}, 1);
  assert(t);
  down("down action 9 2", "result 9 2 0");
  miot_tracked_result_t res;
  assert(mcu_link_take_result(t, &res) && res.outcome == MIOT_DONE);
  exchange("event_occured 9 1", "ok");
  exchange("event_occured 8 1", "error");
  exchange("event_occured 9 4", PURIFIER_LEVELS == 12 ? "ok" : "error");
#endif
  assert(mcu_link_set_speed(PURIFIER_LEVELS));
#if (TEST_ID == PURIFIER_ID_MEB1)
  down("down set_properties 2 1 true 2 4 2 14 1 14", "result 2 1 0 2 4 0 14 1 0");
#elif (TEST_ID == PURIFIER_ID_ZA1)
  down("down set_properties 2 1 true 2 5 2 10 10 14", "result 2 1 0 2 5 0 10 10 0");
#else
  down("down set_properties 2 1 true 2 4 2 9 5 11", "result 2 1 0 2 4 0 9 5 0");
#endif
  assert(!mcu_link_power_readback_ready());
  core();
}

static void fan_limits(void) {
#if (TEST_ID == PURIFIER_ID_MB5) || (TEST_ID == PURIFIER_ID_VB4)
  const unsigned maximum = 12;
#else
  const unsigned maximum = 15;
#endif
  for (unsigned speed = 0; speed <= maximum; ++speed) {
    uint8_t percent = purifier_speed_to_percent(speed);
    assert(purifier_percent_to_speed(percent) == speed);
  }
  assert(purifier_speed_to_percent(maximum + 1) == 0);
  assert(purifier_percent_to_speed(100) == maximum);
  assert(purifier_external_step(250, 0) == maximum);
  uint32_t manual = (1u << 24) | (1u << 14) | (3u << 11);
  assert(purifier_schedule_valid(manual) == PURIFIER_HAS_MANUAL);
}

int main(void) {
#if PURIFIER_UNIFIED
  purifier_id = TEST_ID;
#endif
  assert(purifier_id == TEST_ID);
  fan_limits();
  identify();
  polling();
  product_fields();
  requests();
  purifier_snapshot_t s;
  exchange(PURIFIER_MODERN ? "properties_changed 2 2 2" : "properties_changed 2 2 4", "ok");
  mcu_link_snapshot(&s);
  assert(!s.temperature.valid && !s.humidity.valid && s.pm25.valid);
  exchange(PURIFIER_MODERN ? "properties_changed 2 2 1" : "properties_changed 2 2 3", "ok");
  mcu_link_snapshot(&s);
  assert(s.temperature.valid && s.humidity.valid && !s.pm25.valid);
#if TEST_ID == PURIFIER_ID_MB5 || TEST_ID == PURIFIER_ID_VB4
  /* Humidity fault of the original firmware, then a missing filter tag. */
  exchange("properties_changed 2 2 3 4 4 228", "ok");
  mcu_link_snapshot(&s);
  assert(!s.temperature.valid && !s.humidity.valid && s.pm25.valid);
  exchange("properties_changed 2 2 4 4 1 0", "ok");
  mcu_link_snapshot(&s);
  assert(s.fault.valid && s.fault.value == 4 && s.filter_life.value == 0);
  assert(s.temperature.valid && s.humidity.valid && s.pm25.valid);
  miot_mb3_value_t days;
  assert(mcu_link_get(4, 4, &days) && days.number == 228);
  assert(mcu_link_refusal(MIOT_SET, &(miot_property_t){4, 4, "1"}) == -4002);
  /* The filter tag, the country and service 11 are read on request only. */
  exchange("properties_changed 9 2 1650 9 8 1 9 10 -1 11 3 0 11 4 0 12 1 \"1:5:4:3:2:1:4\" "
           "12 3 \"25\"",
           "ok");
  assert(mcu_link_get(12, 3, &days) && !strcmp(days.lexical, "\"25\""));
  assert(mcu_link_get(9, 10, &days) && days.number == -1);
  assert(mcu_link_refusal(MIOT_GET, &(miot_property_t){12, 5, ""}) == 0);
  assert(mcu_link_refusal(MIOT_SET, &(miot_property_t){9, 10, "40"}) == 0);
  assert(mcu_link_refusal(MIOT_SET, &(miot_property_t){12, 1, "\"1\""}) == -4002);
  assert(mcu_link_refusal(MIOT_GET, &(miot_property_t){9, 12, ""}) == (PURIFIER_VB4 ? 0 : -4001));
#endif
  miot_uart_test_rx_loss(now);
  exchange("partial line", "error"); // discard through the next CR
  assert(mcu_link_desynchronized() && !mcu_link_readback_healthy());
  core();
  assert(!mcu_link_desynchronized());
  printf("PASS %s startup, polling, settings, events, recovery and service 91\n",
         MIOT_PRODUCT_MODEL);
}
