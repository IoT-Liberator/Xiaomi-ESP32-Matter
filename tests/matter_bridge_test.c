#include "matter_bridge.h"
#include "miot_map_3h.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static char output[4096];
static bool write_wire(void *ctx, const char *data, size_t count) {
  (void)ctx;
  assert(strlen(output) + count < sizeof(output));
  strncat(output, data, count);
  return true;
}
static void expect(const char *value) {
  assert(strcmp(output, value) == 0);
  output[0] = 0;
}
static void snapshot_at(uint32_t now, purifier_snapshot_t *s) {
  miot_uart_test_time(now);
  matter_bridge_snapshot(s);
}
static void concurrent_update(void) {
  miot_uart_test_feed("properties_changed 3 6 43\r", 1001);
  expect("ok\r");
}
int main(void) {
  for (unsigned speed = 0; speed <= 15; ++speed) {
    uint8_t percent = matter_bridge_speed_to_percent(speed);
    assert(percent <= 100);
    assert(matter_bridge_percent_to_speed(percent) == speed);
  }
  assert(matter_bridge_percent_to_speed(1) == 1);
  assert(matter_bridge_percent_to_speed(100) == 15);
  assert(matter_bridge_percent_to_speed(101) == 0);
  assert(matter_bridge_speed_to_percent(16) == 0);
  assert(!matter_bridge_percent(101));
  assert(!matter_bridge_speed(16));
  miot_uart_test_io(write_wire, NULL);
  assert(miot_map_init());
  assert(!miot_map_readback_healthy());
  assert(matter_bridge_speed(1));
  miot_uart_test_feed("get_down\r", 1);
  expect("down set_properties 2 2 true 2 5 2 10 10 0\r");
  assert(miot_uart_test_guard_armed());
  miot_uart_test_feed("result 2 2 0 2 5 0 10 10 0\r", 2);
  expect("ok\r");
  purifier_snapshot_t s;
  snapshot_at(3, &s);
  assert(!s.power.valid); // SET acknowledgement is not state feedback.
  assert(matter_bridge_percent(100));
  miot_uart_test_feed("get_down\r", 501);
  expect("down set_properties 2 2 true 2 5 2 10 10 14\r");
  miot_uart_test_feed("result 2 2 0 2 5 0 10 10 0\r", 502);
  expect("ok\r");
  assert(matter_bridge_speed(0));
  miot_uart_test_feed("get_down\r", 1001);
  expect("down set_properties 2 2 false\r");
  miot_uart_test_feed("result 2 2 0\r", 1002);
  expect("ok\r");
  miot_uart_test_feed(
      "properties_changed 2 2 true 2 5 3 2 4 2 3 6 12.5 3 7 45 3 8 -12.3 10 8 800\r", 1010);
  expect("ok\r");
  snapshot_at(1011, &s);
  assert(s.power.valid && s.power.value && s.mode.value == 3 && s.preset.value == 2);
  assert(s.pm25.valid && s.pm25.value == 12.5 && s.temperature.valid &&
         s.temperature.value == -12.3);
  assert(s.humidity.valid && s.rpm.valid && s.rpm.value == 800);
  assert(!miot_map_readback_healthy()); // unsolicited notifications are not a matched core GET.
  for (unsigned fault = 3; fault <= 5; ++fault) {
    char frame[64];
    snprintf(frame, sizeof(frame), "properties_changed 2 1 %u\r", fault);
    miot_uart_test_feed(frame, 1020 + fault);
    expect("ok\r");
    snapshot_at(1030, &s);
    assert(s.pm25.valid == (fault != 3));
    assert(s.humidity.valid == (fault != 4));
    assert(s.temperature.valid == (fault != 5));
  }
  assert(!miot_map_power_readback_ready());
  miot_property_t power_get = {.siid = 2, .piid = 2};
  assert(miot_uart_request(MIOT_GET, &power_get, 1));
  miot_uart_test_feed("get_down\r", 1501);
  expect("down get_properties 2 2\r");
  assert(!miot_uart_test_guard_armed());
  miot_uart_test_feed("result 2 2 0 true\r", 1502);
  expect("ok\r");
  assert(miot_map_power_readback_ready());
  assert(matter_bridge_speed(0));
  assert(!miot_map_power_readback_ready()); // queued power request blocks Toggle
  miot_uart_test_feed("get_down\r", 2001);
  expect("down set_properties 2 2 false\r");
  miot_uart_test_feed("result 2 2 0\r", 2002);
  expect("ok\r");
  miot_uart_test_tick(10000);
  assert(!miot_map_power_readback_ready()); // elapsed time never substitutes for readback
  miot_uart_test_feed("properties_changed 2 2 false\r", 10001);
  expect("ok\r");
  assert(!miot_map_power_readback_ready()); // require matched GET after SET
  assert(miot_uart_request(MIOT_GET, &power_get, 1));
  miot_uart_test_feed("get_down\r", 10002);
  expect("down get_properties 2 2\r");
  assert(!miot_uart_test_guard_armed());
  miot_uart_test_feed("result 2 2 0 false\r", 10003);
  expect("ok\r");
  assert(miot_map_power_readback_ready());
  snapshot_at(191010, &s);
  assert(!s.power.valid && !s.pm25.valid && !s.temperature.valid && !s.humidity.valid);
  snapshot_at(181010, NULL);
  miot_uart_test_feed("properties_changed 3 6 42\r", UINT32_MAX - 10);
  expect("ok\r");
  snapshot_at(10, &s);
  assert(s.pm25.valid && s.pm25.value == 42); // millisecond wrap
  miot_uart_test_time(1000);
  miot_uart_test_before_lock(concurrent_update);
  matter_bridge_snapshot(&s);
  assert(s.reference_ms == 1001 && s.pm25.valid && s.pm25.value == 43);
  miot_property_t action = {.siid = 4, .piid = 1};
  assert(miot_uart_request(MIOT_ACTION, &action, 1));
  miot_uart_test_feed("get_down\r", 2000);
  expect("down action 4 1\r");
  assert(miot_uart_test_guard_armed());
  miot_uart_test_feed("result 4 1 -4001\r", 2001);
  expect("ok\r");
  assert(!miot_uart_test_guard_armed());
  /* Both recovery paths must keep unsolicited telemetry behind the core GET barrier. */
  for (unsigned reset = 0; reset < 2; ++reset) {
    uint32_t now = 3000 + reset * 1000;
    miot_uart_test_time(now);
    if (reset)
      assert(miot_uart_confirm_peer_reset());
    else
      miot_uart_test_rx_loss(now);
    miot_uart_test_feed("\r", now); // Resynchronize the discarded RX fragment.
    expect("error\r");
    miot_uart_test_feed("properties_changed 2 2 true 2 5 0 3 6 12.5\r", now + 1);
    expect("ok\r");
    snapshot_at(now + 2, &s);
    assert(s.power.valid && s.mode.valid && s.pm25.valid);
    assert(!s.link_ok && !miot_map_readback_healthy());
    miot_property_t core[] = {{.siid = 2, .piid = 2}, {.siid = 2, .piid = 5}};
    assert(miot_uart_request(MIOT_GET, core, 2));
    miot_uart_test_feed("get_down\r", now + 501);
    expect("down get_properties 2 2 2 5\r");
    miot_uart_test_feed("result 2 2 0 true 2 5 0 0\r", now + 502);
    expect("ok\r");
    snapshot_at(now + 503, &s);
    assert(s.link_ok && miot_map_readback_healthy());
  }
  puts("Matter bridge tests passed");
}
