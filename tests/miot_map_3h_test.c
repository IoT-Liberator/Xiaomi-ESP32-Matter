#include "matter_bridge.h"
#include "miot_map_3h.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
static char wire[2048];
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
static unsigned sunk, sunk_key, sunk_count;
static char sunk_value[MIOT_VALUE_MAX + 1];
static void sink(void *context, uint16_t siid, uint16_t eiid, const miot_property_t *arguments,
                 size_t count) {
  assert(context == &sunk);
  ++sunk;
  sunk_key = siid * 100u + eiid;
  sunk_count = (unsigned)count;
  if (count)
    snprintf(sunk_value, sizeof(sunk_value), "%u=%s", arguments[count - 1].piid,
             arguments[count - 1].value);
}
static void concurrent_cache_update(void) {
  miot_uart_test_feed("properties_changed 2 2 false 2 5 0 5 1 true\r", 1001);
  expect("ok\r");
}
static void concurrent_readback(void) {
  miot_uart_test_feed("result 2 2 0 true 2 5 0 0\r", 1502);
  expect("ok\r");
}
int main(void) {
  miot_mb3_value_t v;
  uint16_t ble_product = 1, ble_version = 1;
  miot_uart_ble_config(&ble_product, &ble_version);
  assert(ble_product == 0 && ble_version == 0);
  assert(!miot_uart_start());
  assert(miot_uart_desynchronized());
  assert(!miot_uart_set_network("local"));
  assert(!miot_uart_request(MIOT_GET, NULL, 0));
  assert(!miot_uart_cached(2, 2, NULL));
  miot_uart_start_heartbeat();
  miot_uart_test_io(output, NULL);
  assert(miot_map_init());
  assert(miot_uart_start());
  miot_uart_test_feed("mcu_version 0100\r", 1); /* known: no version request on the first poll */
  expect("ok\r");
  assert(!miot_map_get(2, 2, &v));
  assert(!miot_map_get(99, 99, &v));
  assert(!miot_map_get(2, 2, NULL));
  assert(!miot_map_set(2, 4, NULL));
  assert(!miot_map_set(2, 4, "two words"));
  assert(!miot_map_apply_favorite_level(15));
  assert(miot_map_apply_power(true));
  miot_uart_ble_config(&ble_product, &ble_version);
  assert(ble_product == 0 && ble_version == 0);
  miot_uart_test_feed("ble_config set 1182 0007\r", 1);
  expect("ok\r");
  miot_uart_ble_config(&ble_product, &ble_version);
  assert(ble_product == 1182 && ble_version == 7);
  miot_uart_test_feed("get_down\r", 1);
  expect("down set_properties 2 2 true\r");
  miot_uart_test_feed("result 2 2 0\r", 2);
  expect("ok\r");
  assert(!miot_map_get(2, 2, &v));
  miot_uart_test_feed("properties_changed 2 2 true 3 6 12.5 3 7 45 3 8 23.4 4 3 80 4 5 200\r", 3);
  expect("ok\r");
  assert(miot_map_get(3, 8, &v) && fabs(v.number - 23.4) < 0.001 && v.updated_ms == 3);
  assert(miot_map_get(2, 2, &v) && v.type == MB3_BOOL && v.number == 1);
  uint16_t siid, piid;
  assert(miot_map_property_count() == 24);
  assert(miot_map_property_at(1, &siid, &piid, &v));
  assert(siid == 2 && piid == 2 && v.type == MB3_BOOL);
  assert(!miot_map_property_at(24, &siid, &piid, &v));
  assert(!miot_map_property_at(0, NULL, &piid, &v));
  assert(!miot_map_property_at(0, &siid, NULL, &v));
  assert(!miot_map_property_at(0, &siid, &piid, NULL));
  miot_uart_test_feed("properties_changed 13 5 \"ready\" 8 1 \"power\" 15 5 false 2 1 0\r", 4);
  expect("ok\r");
  assert(miot_map_get(13, 5, &v) && v.type == MB3_STRING);
  miot_uart_test_feed(
      "properties_changed 3 6 14 3 7 101\rproperties_changed 2 2 1\rproperties_changed 3 8 "
      "-41\rproperties_changed 13 5 1\rproperties_changed 10 10 -1\r",
      5);
  /* Out of range or of the wrong type: each element is dropped alone and the line answered ok
   * (docs/MIOT_PROTOCOL.md); 3:6 = 14 is in range and taken. */
  expect("ok\rok\rok\rok\rok\r");
  assert(miot_map_get(3, 6, &v) && v.number == 14);
  assert(miot_map_get(2, 2, &v) && v.type != MB3_INTEGER);
  assert(miot_map_get(13, 5, &v) && v.type == MB3_STRING);
  miot_uart_test_feed("properties_changed 40 1 \"unknown property retained\"\revent_occured 8 1\r",
                      6);
  expect("ok\rok\r");
  miot_cache_entry_t raw;
  assert(miot_uart_cached(40, 1, &raw));
  /* A property outside the curated table reads back as the MCU spelled it, for a LAN caller. */
  assert(miot_map_get(40, 1, &v) && v.type == MB3_STRING &&
         !strcmp(v.lexical, "\"unknown property retained\""));
  /* The favourite is 15 while the favourite speed is not one of the list's. */
  miot_uart_test_feed("properties_changed 10 10 15\r", 6);
  expect("ok\r");
  assert(miot_map_get(10, 10, &v) && v.number == 15);
  /* An occurrence reaches the receiver once, with its arguments, and is acknowledged to the
   * MCU either way; a refused line reaches nobody; without a receiver it is acknowledged. */
  assert(!sunk);
  miot_map_set_event_sink(sink, &sunk);
  miot_uart_test_feed("event_occured 9 2\revent_occured 15 1 1 3\revent_occured 15 1 1\r", 7);
  expect("ok\rok\rerror\r");
  assert(sunk == 2 && sunk_key == 1501 && sunk_count == 1 && !strcmp(sunk_value, "1=3"));
  assert(!miot_uart_cached(15, 1, &raw) && !miot_uart_cached(9, 2, &raw));
  miot_map_set_event_sink(NULL, NULL);
  miot_uart_test_feed("event_occured 9 2\r", 8);
  expect("ok\r");
  assert(sunk == 2);
  assert(miot_map_apply_favorite_level(7));
  miot_uart_test_feed("get_down\r", 501);
  expect("down set_properties 2 5 2 10 10 7\r");
  miot_uart_test_feed("result 2 5 0 10 10 0\r", 502);
  expect("ok\r");
  /* The level the MCU took is the favourite at once, before its own report. */
  purifier_snapshot_t state;
  matter_bridge_snapshot(&state);
  assert(state.power.valid && state.power.value && state.favorite.valid &&
         state.favorite.value == 7);
  miot_uart_test_feed("properties_changed 10 10 7\r", 503);
  expect("ok\r");
  matter_bridge_snapshot(&state);
  assert(state.favorite.valid && state.favorite.value == 7);
  matter_bridge_snapshot(NULL);
  assert(miot_map_poll());
  miot_uart_test_feed("get_down\r", 1001);
  expect("down get_properties 2 2 2 5 10 10 3 6 3 7 3 8 2 1 2 4\r");
  miot_uart_test_feed(
      "result 2 2 0 false 2 5 0 3 10 10 0 9 3 6 0 21 3 7 0 42 3 8 0 24.0 2 1 0 0 2 4 0 1\r", 1002);
  expect("ok\r");
  assert(miot_map_get(2, 5, &v) && v.number == 3);
  assert(miot_map_get(2, 4, &v) && v.number == 1);
  assert(miot_map_readback_healthy());
  assert(miot_map_apply_mode(1));
  miot_uart_test_feed("get_down\r", 1501);
  expect("down set_properties 2 5 1\r");
  miot_uart_test_tick(6000);
  /* Expired as stock (docs/MIOT_PROTOCOL.md): released, nothing latched or kept armed. */
  assert(!miot_uart_desynchronized() && !miot_uart_test_guard_armed());
  assert(miot_map_init());
  miot_uart_start_heartbeat();
  miot_uart_test_tick(66000);
  miot_uart_test_feed("get_down\r", 66000);
  expect("down set_properties 13 9 60\r");
  // Clear the heartbeat RPC by explicit simulated MCU reset, then require fresh core readback.
  miot_uart_test_feed("result 13 9 0\r", 66001);
  expect("ok\r");
  assert(miot_uart_confirm_peer_reset());
  assert(!miot_map_readback_healthy() && !miot_map_apply_power(true));
  assert(miot_map_poll());
  miot_uart_test_feed("\rget_down\r", 66002);
  expect("error\rdown get_properties 2 2 2 5 10 10 3 6 3 7 3 8 2 1 2 4\r");
  // Sensors the MCU cannot read answer with an error code: power and mode decide the health.
  miot_uart_test_feed(
      "result 2 2 0 false 2 5 0 0 10 10 0 0 3 6 -4001 3 7 -4001 3 8 -4001 2 1 0 0 2 "
      "4 0 1\r",
      66003);
  expect("ok\r");
  assert(miot_map_readback_healthy() && miot_map_power_readback_ready());
  assert(!miot_map_get(3, 6, &v));
  miot_uart_maintenance_blocked(true);
  miot_uart_test_feed("restore\r", 66004);
  expect("error\r");
  miot_uart_maintenance_blocked(false);
  miot_uart_test_feed("restore\r", 66005);
  expect("ok\r");
  assert(!miot_map_apply_power(true)); // A factory reset pauses RPCs like a reboot.
  miot_uart_test_tick(66255);
  assert(miot_uart_take_lifecycle() == MIOT_LIFE_NONE); // Not the 250 ms of a window.
  miot_uart_test_tick(70004);
  assert(miot_uart_take_lifecycle() == MIOT_LIFE_NONE);
  miot_uart_test_tick(70005);
  assert(miot_uart_take_lifecycle() == MIOT_LIFE_FACTORY_RESET);
  assert(miot_uart_take_lifecycle() == MIOT_LIFE_NONE);
  assert(!miot_uart_begin_maintenance()); // Reset work still owns its lease after dequeue.
  miot_uart_lifecycle_finished();
  assert(miot_map_set(5, 1, "true"));
  miot_uart_test_feed("get_down\rresult 5 1 0\r", 71000);
  expect("down set_properties 5 1 true\rok\r");
  // A factory reset is admitted only on an idle link: not while a request awaits its result.
  miot_uart_test_tick(97000);
  assert(miot_map_set(5, 1, "false"));
  miot_uart_test_feed("get_down\r", 97000);
  expect("down set_properties 5 1 false\r");
  miot_uart_test_feed("restore\r", 97001);
  expect("error\r");
  miot_uart_test_feed("result 5 1 0\r", 97002);
  expect("ok\r");
  assert(miot_uart_take_lifecycle() == MIOT_LIFE_NONE);
  miot_uart_test_tick(100000);
  assert(miot_uart_schedule_lifecycle(MIOT_LIFE_REBOOT));
  assert(!miot_map_apply_power(true));
  assert(!miot_uart_begin_maintenance());
  miot_uart_test_tick(104000);
  assert(miot_uart_take_lifecycle() == MIOT_LIFE_REBOOT);
  assert(!miot_map_apply_power(true)); // Pause survives dequeue until executor completion.
  miot_uart_lifecycle_finished();
  assert(!miot_uart_update_leased());
  assert(miot_uart_begin_maintenance());
  assert(miot_uart_update_leased()); /* the Cloud's handshake waits for it (step 5) */
  assert(!miot_uart_begin_maintenance());
  assert(!miot_uart_schedule_lifecycle(MIOT_LIFE_COMMISSION));
  assert(miot_uart_quiesce_for_maintenance());
  assert(!miot_map_apply_power(true));
  miot_uart_test_tick(130000); // Suppress periodic heartbeat through asynchronous OTA apply.
  miot_uart_test_feed("get_down\r", 130000);
  // An update shows the stock `updating` state for as long as it holds the lease.
  expect("down MIIO_net_change updating\r");
  miot_uart_test_feed("get_down\r", 130001);
  // A started engine knows no MCU version: asked once, on the first idle poll.
  expect("down MIIO_mcu_version_req\r");
  miot_uart_test_feed("get_down\r", 130002);
  expect("down none\r");
  // The network's own state is kept meanwhile, not shown.
  assert(miot_uart_set_network("cloud"));
  assert(!miot_uart_set_network("bogus"));
  miot_uart_test_feed("get_down\r", 130002);
  expect("down none\r");
  // The update's written share joins the lease's `updating`, and reaches the MCU while the UART
  // is quiesced for the apply; 50 is the last step before the restart.
  assert(miot_uart_progress(37));
  miot_uart_test_feed("get_down\r", 130002);
  expect("down MIIO_net_change updating 37\r");
  assert(!miot_uart_progress(MCU_PROGRESS_POLL));
  assert(!miot_uart_progress(101));
  assert(miot_uart_progress(50));
  miot_uart_test_feed("get_down\r", 130002);
  expect("down MIIO_net_change updating 50\r");
  (void)miot_uart_progress(MCU_PROGRESS_END); // a start's end does not end a lease
  miot_uart_test_feed("get_down\r", 130002);
  expect("down none\r");
  miot_uart_maintenance_blocked(false);
  assert(!miot_uart_update_leased()); /* released with the lease */
  miot_uart_test_feed("get_down\r", 130003); // The resumed heartbeat goes first.
  expect("down set_properties 13 9 60\r");
  miot_uart_test_feed("result 13 9 0\r", 130004);
  expect("ok\r");
  miot_uart_test_feed("get_down\r", 130005);
  expect("down MIIO_net_change cloud\r");
  // A start after an update shows its steps without a lease; the trial's release of the lease
  // does not end them, only the end of the start's steps does.
  assert(miot_uart_progress(51));
  miot_uart_test_feed("get_down\r", 130006);
  expect("down MIIO_net_change updating 51\r");
  assert(miot_uart_set_network("local"));
  miot_uart_maintenance_blocked(true);
  miot_uart_maintenance_blocked(false);
  assert(miot_uart_progress(100));
  miot_uart_test_feed("get_down\r", 130007);
  expect("down MIIO_net_change updating 100\r");
  (void)miot_uart_progress(MCU_PROGRESS_END);
  miot_uart_test_feed("get_down\r", 130008);
  expect("down MIIO_net_change local\r");
  (void)miot_uart_progress(MCU_PROGRESS_END); // nothing left to end
  miot_uart_test_feed("get_down\r", 130009);
  expect("down none\r");
  assert(miot_map_apply_power(true));
  assert(miot_map_init());
  wire[0] = 0;
  miot_property_t tracked = {.siid = 2, .piid = 2, .value = "true"};
  /* Every read, write and action goes to the MCU, which answers each with its own code, as the
   * stock module relays them: filter reset 4:1, the favourite speed 10:7 and an unknown id
   * included. Only a value the line cannot carry is refused here, as a bad value. */
  assert(miot_map_refusal(MIOT_SET, &tracked) == 0);
  assert(miot_map_refusal(MIOT_GET, &tracked) == 0);
  miot_property_t act = {.siid = 8, .piid = 1};
  assert(miot_map_refusal(MIOT_ACTION, &act) == 0);
  act.siid = 4, act.piid = 1;
  assert(miot_map_refusal(MIOT_ACTION, &act) == 0);
  assert(miot_map_refusal(MIOT_ACTION, NULL) == -4003);
  miot_property_t rpm = {.siid = 10, .piid = 7, .value = "1200"};
  assert(miot_map_refusal(MIOT_SET, &rpm) == 0);
  miot_property_t bad = {.siid = 99, .piid = 1};
  assert(miot_map_refusal(MIOT_GET, &bad) == 0);
  strcpy(bad.value, "two words");
  assert(miot_map_refusal(MIOT_SET, &bad) == -4005);
  memset(bad.value, 'x', sizeof bad.value);
  assert(miot_map_refusal(MIOT_SET, &bad) == -4005);
  miot_tracked_result_t completion;
  uint32_t ticket = miot_uart_request_tracked(MIOT_SET, &tracked, 1);
  assert(ticket);
  assert(!miot_uart_request_tracked(MIOT_SET, &tracked, 1));
  assert(!miot_uart_take_result(ticket, &completion));
  assert(!miot_uart_take_result(ticket, NULL));
  assert(!miot_uart_take_result(0, &completion));
  /* Ordinary writes must not replace an observed write with the same property. */
  assert(miot_map_apply_power(false));
  miot_uart_test_feed("get_down\r", 200000);
  // A fresh start reports its network state even when it is still the initial `unprov`.
  expect("down MIIO_net_change unprov\r");
  miot_uart_test_feed("get_down\r", 200000);
  expect("down MIIO_mcu_version_req\r"); // and the MCU's version, once
  miot_uart_test_feed("get_down\r", 200000);
  expect("down none\r");
  /* Above enqueue was at the previous test clock; both unsent requests expire. */
  assert(miot_uart_take_result(ticket, &completion));
  assert(completion.outcome == MIOT_EXPIRED);
  assert(!miot_uart_take_result(ticket, &completion));
  ticket = miot_uart_request_tracked(MIOT_SET, &tracked, 1);
  assert(ticket);
  assert(miot_map_apply_power(false));
  miot_uart_test_feed("get_down\r", 200001);
  expect("down set_properties 2 2 true\r");
  miot_uart_test_feed("result 2 2 0\r", 200002);
  expect("ok\r");
  assert(miot_uart_take_result(ticket, &completion));
  assert(completion.outcome == MIOT_DONE && completion.status[0] == 0);
  miot_uart_test_feed("get_down\r", 200501);
  expect("down set_properties 2 2 false\r");
  miot_uart_test_feed("result 2 2 -4001\r", 200502);
  expect("ok\r");
  ticket = miot_uart_request_tracked(MIOT_SET, &tracked, 1);
  assert(ticket);
  miot_uart_test_feed("get_down\r", 201002);
  expect("down set_properties 2 2 true\r");
  miot_uart_test_tick(205002);
  assert(miot_uart_take_result(ticket, &completion));
  /* Expired, its result unknown to the caller; the link takes the next request (no retry). */
  assert(completion.outcome == MIOT_EXPIRED && !miot_uart_desynchronized());
  assert(miot_uart_request_tracked(MIOT_SET, &tracked, 1));
  assert(miot_map_init());
  wire[0] = 0;
  // All scalar freshness consumers use the clock captured by miot_map_get.
  const uint16_t addresses[][2] = {{2, 2}, {2, 5}, {5, 1}};
  for (unsigned i = 0; i < 3; ++i) {
    miot_uart_test_time(1000);
    miot_uart_test_before_lock(concurrent_cache_update);
    assert(miot_map_get(addresses[i][0], addresses[i][1], &v));
    assert(v.updated_ms == 1001 && v.reference_ms == 1001);
    assert(v.reference_ms - v.updated_ms < 180000u);
  }
  miot_property_t core[] = {{.siid = 2, .piid = 2}, {.siid = 2, .piid = 5}};
  assert(miot_uart_request(MIOT_GET, core, 2));
  miot_uart_test_feed("get_down\r", 1501);
  expect("down get_properties 2 2 2 5\r");
  miot_uart_test_before_lock(concurrent_readback);
  miot_diagnostics_t diagnostics;
  miot_uart_get_diagnostics(&diagnostics);
  assert(diagnostics.readback_seen && diagnostics.last_readback_ms == 1502);
  assert(diagnostics.reference_ms == 1502);
  assert(diagnostics.reference_ms - diagnostics.last_readback_ms == 0);
  miot_uart_test_feed("properties_changed 5 1 false\r", UINT32_MAX - 10);
  expect("ok\r");
  miot_uart_test_time(10);
  assert(miot_map_get(5, 1, &v) && v.reference_ms - v.updated_ms == 21);
  miot_uart_test_time(180000);
  assert(miot_map_get(5, 1, &v) && v.reference_ms - v.updated_ms >= 180000u);
  /* An observed write of 13:9 reaches the MCU as the caller gave it, and an observed toggle as
   * an argument-free action, after which the power state has to be read again. */
  miot_property_t aqi = {.siid = 13, .piid = 9, .value = "5"};
  miot_uart_test_time(190000);
  ticket = miot_uart_request_tracked(MIOT_SET, &aqi, 1);
  assert(ticket);
  miot_uart_test_feed("get_down\r", 190000);
  expect("down set_properties 13 9 5\r");
  miot_uart_test_feed("result 13 9 0\r", 190001);
  expect("ok\r");
  assert(miot_uart_take_result(ticket, &completion));
  assert(completion.outcome == MIOT_DONE && completion.status[0] == 0);
  assert(miot_map_power_readback_ready());
  act.siid = 8, act.piid = 1;
  ticket = miot_uart_request_tracked(MIOT_ACTION, &act, 1);
  assert(ticket);
  miot_uart_test_feed("get_down\r", 190501);
  expect("down action 8 1\r");
  miot_uart_test_feed("result 8 1 0\r", 190502);
  expect("ok\r");
  assert(miot_uart_take_result(ticket, &completion));
  assert(completion.outcome == MIOT_DONE && completion.status[0] == 0);
  assert(!miot_map_power_readback_ready());
  puts("MB3 mapping tests passed");
}
