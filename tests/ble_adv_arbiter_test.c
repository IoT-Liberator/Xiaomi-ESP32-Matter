/* The rule that shares the one advertising set (main/ble_adv_arbiter.h). */
#include "ble_adv_arbiter.h"

#include <assert.h>
#include <stdio.h>

#define SLOW 800u /* the Matter SDK's slow interval on this platform: 500 ms */
#define FAST 40u  /* its fast interval: 25 ms */

static ble_adv_inputs_t inputs(ble_matter_adv_t matter, ble_vendor_offer_t vendor, uint32_t now) {
  ble_adv_inputs_t in = {0};
  in.matter = matter;
  in.matter_itvl_max = matter == BLE_MATTER_ADV_FAST ? FAST : SLOW;
  in.vendor = vendor;
  in.now_ms = now;
  return in;
}

static void classification(void) {
  assert(ble_adv_classify_matter(false, FAST, FAST) == BLE_MATTER_ADV_IDLE);
  assert(ble_adv_classify_matter(true, FAST, FAST) == BLE_MATTER_ADV_FAST);
  assert(ble_adv_classify_matter(true, FAST + 1u, FAST) == BLE_MATTER_ADV_SLOW);
  assert(ble_adv_classify_matter(true, SLOW, FAST) == BLE_MATTER_ADV_SLOW);
}

static void vendor_slice(void) {
  /* 500 ms of Matter's own interval leave 700 ms of the 1200 ms pause. */
  assert(ble_adv_vendor_slice_ms(SLOW) == 700);
  assert(ble_adv_vendor_slice_ms(240) == BLE_ADV_VENDOR_SLICE_MAX_MS);
  /* 900 ms leave exactly the shortest slice; one unit more leaves none. */
  assert(ble_adv_vendor_slice_ms(1440) == BLE_ADV_VENDOR_SLICE_MIN_MS);
  assert(ble_adv_vendor_slice_ms(1441) == 0);
  assert(ble_adv_vendor_slice_ms(1920) == 0);
  assert(ble_adv_vendor_slice_ms(0xffff) == 0);
}

static void nothing_to_offer_is_never_advertised(void) {
  const ble_matter_adv_t matter[] = {BLE_MATTER_ADV_IDLE, BLE_MATTER_ADV_FAST, BLE_MATTER_ADV_SLOW};
  for (size_t m = 0; m < 3; m++)
    for (uint32_t now = 0; now < 20000; now += 37) {
      ble_adv_inputs_t in = inputs(matter[m], BLE_VENDOR_NOTHING, now);
      ble_adv_decision_t d = ble_adv_arbitrate(&in);
      assert(d.owner == (matter[m] == BLE_MATTER_ADV_IDLE ? BLE_ADV_NOBODY : BLE_ADV_MATTER));
      assert(d.hold_ms == 0 && !d.close_vendor);
    }
}

static void fast_matter_is_alone(void) {
  const ble_vendor_offer_t vendor[] = {BLE_VENDOR_UNPROVISIONED, BLE_VENDOR_PROVISIONED};
  for (size_t v = 0; v < 2; v++)
    for (uint32_t now = 0; now < 40000; now += 13) {
      ble_adv_inputs_t in = inputs(BLE_MATTER_ADV_FAST, vendor[v], now);
      ble_adv_decision_t d = ble_adv_arbitrate(&in);
      assert(d.owner == BLE_ADV_MATTER && d.hold_ms == 0);
    }
}

/* Walks one hour of slow advertising a millisecond at a time and measures both shares. */
static void slow_matter_alternates(void) {
  uint32_t since = 0xfffffc00u; /* the cycle is anchored where Matter asked, across the wrap */
  uint32_t matter_ms = 0, vendor_ms = 0, vendor_run = 0, longest_vendor_run = 0;
  for (uint32_t elapsed = 0; elapsed < 3600000; elapsed++) {
    ble_adv_inputs_t in = inputs(BLE_MATTER_ADV_SLOW, BLE_VENDOR_UNPROVISIONED, since + elapsed);
    in.matter_since_ms = since;
    ble_adv_decision_t d = ble_adv_arbitrate(&in);
    uint32_t phase = elapsed % 2700;
    assert(d.owner == (phase < 2000 ? BLE_ADV_MATTER : BLE_ADV_VENDOR));
    /* The next decision is due exactly at the next boundary. */
    assert(d.hold_ms == (phase < 2000 ? 2000 - phase : 2700 - phase));
    if (d.owner == BLE_ADV_VENDOR) {
      assert(d.itvl == BLE_ADV_VENDOR_SLICE_ITVL);
      vendor_ms++;
      if (++vendor_run > longest_vendor_run)
        longest_vendor_run = vendor_run;
    } else {
      matter_ms++;
      vendor_run = 0;
    }
  }
  /* Matter is never off the air for longer than the vendor's slice, and has most of the time. */
  assert(longest_vendor_run == 700);
  assert(longest_vendor_run + 500 <= BLE_ADV_MATTER_GAP_MAX_MS);
  assert(matter_ms > 2 * vendor_ms);
  /* Asking again restarts the cycle with Matter's slice. */
  ble_adv_inputs_t in = inputs(BLE_MATTER_ADV_SLOW, BLE_VENDOR_UNPROVISIONED, 12345);
  in.matter_since_ms = 12345;
  assert(ble_adv_arbitrate(&in).owner == BLE_ADV_MATTER);
  /* A provisioned vendor side does not take part: it has nothing a commissioning needs. */
  in = inputs(BLE_MATTER_ADV_SLOW, BLE_VENDOR_PROVISIONED, 2500);
  assert(ble_adv_arbitrate(&in).owner == BLE_ADV_MATTER && ble_adv_arbitrate(&in).hold_ms == 0);
  /* A Matter interval that leaves no room for a slice: Matter alone. */
  in = inputs(BLE_MATTER_ADV_SLOW, BLE_VENDOR_UNPROVISIONED, 2500);
  in.matter_itvl_max = 1920;
  assert(ble_adv_arbitrate(&in).owner == BLE_ADV_MATTER && ble_adv_arbitrate(&in).hold_ms == 0);
}

static void vendor_alone_when_matter_is_idle(void) {
  ble_adv_inputs_t in = inputs(BLE_MATTER_ADV_IDLE, BLE_VENDOR_UNPROVISIONED, 5);
  ble_adv_decision_t d = ble_adv_arbitrate(&in);
  assert(d.owner == BLE_ADV_VENDOR && d.itvl == BLE_ADV_VENDOR_UNPROVISIONED_ITVL);
  assert(d.hold_ms == 0);
  in.vendor = BLE_VENDOR_PROVISIONED;
  d = ble_adv_arbitrate(&in);
  assert(d.owner == BLE_ADV_VENDOR && d.itvl == BLE_ADV_VENDOR_PROVISIONED_ITVL);
}

static void matter_connection_silences_the_vendor(void) {
  const ble_matter_adv_t matter[] = {BLE_MATTER_ADV_IDLE, BLE_MATTER_ADV_FAST, BLE_MATTER_ADV_SLOW};
  const ble_vendor_offer_t vendor[] = {BLE_VENDOR_NOTHING, BLE_VENDOR_UNPROVISIONED,
                                       BLE_VENDOR_PROVISIONED};
  for (size_t m = 0; m < 3; m++)
    for (size_t v = 0; v < 3; v++)
      for (uint8_t session = 0; session < 2; session++)
        for (uint32_t now = 0; now < 6000; now += 50) {
          ble_adv_inputs_t in = inputs(matter[m], vendor[v], now);
          in.matter_connections = 1;
          in.vendor_connections = session;
          in.vendor_authorised = true; /* even an authorised session gives way */
          ble_adv_decision_t d = ble_adv_arbitrate(&in);
          assert(d.owner != BLE_ADV_VENDOR);
          assert(d.owner == (matter[m] == BLE_MATTER_ADV_IDLE ? BLE_ADV_NOBODY : BLE_ADV_MATTER));
          assert(d.close_vendor == (session != 0));
          assert(d.hold_ms == 0);
        }
}

static void one_vendor_session(void) {
  /* A vendor connection: no second vendor advertisement; Matter's goes on without pauses. */
  ble_adv_inputs_t in = inputs(BLE_MATTER_ADV_SLOW, BLE_VENDOR_UNPROVISIONED, 2500);
  in.vendor_connections = 1;
  in.vendor_connected_ms = 2000;
  ble_adv_decision_t d = ble_adv_arbitrate(&in);
  assert(d.owner == BLE_ADV_MATTER && !d.close_vendor);
  /* It is looked at again when the time of an unauthorised session is up. */
  assert(d.hold_ms == BLE_ADV_VENDOR_UNAUTHORISED_MS - 500);
  in.now_ms = 2000 + BLE_ADV_VENDOR_UNAUTHORISED_MS - 1;
  d = ble_adv_arbitrate(&in);
  assert(!d.close_vendor && d.hold_ms == 1);
  in.now_ms = 2000 + BLE_ADV_VENDOR_UNAUTHORISED_MS;
  d = ble_adv_arbitrate(&in);
  assert(d.close_vendor && d.hold_ms == 0);
  /* An authorised session is not timed. */
  in.vendor_authorised = true;
  d = ble_adv_arbitrate(&in);
  assert(!d.close_vendor && d.hold_ms == 0 && d.owner == BLE_ADV_MATTER);
  in.matter = BLE_MATTER_ADV_IDLE;
  d = ble_adv_arbitrate(&in);
  assert(d.owner == BLE_ADV_NOBODY && !d.close_vendor);
  /* The vendor side lost what it offered: its connection goes. */
  in.vendor = BLE_VENDOR_NOTHING;
  assert(ble_adv_arbitrate(&in).close_vendor);
  /* The session clock survives the wrap of the millisecond clock. */
  in = inputs(BLE_MATTER_ADV_IDLE, BLE_VENDOR_UNPROVISIONED, 100);
  in.vendor_connections = 1;
  in.vendor_connected_ms = 0xffffff00u;
  d = ble_adv_arbitrate(&in);
  assert(!d.close_vendor && d.hold_ms == BLE_ADV_VENDOR_UNAUTHORISED_MS - 356);
}

/* A connection made while the advertisement was being changed is nobody's yet: the vendor is
 * silent as for a Matter connection, a vendor session is left alone, and it is given the time
 * of an unauthorised session to show whose it is. */
static void contested_connection(void) {
  const ble_matter_adv_t matter[] = {BLE_MATTER_ADV_IDLE, BLE_MATTER_ADV_FAST, BLE_MATTER_ADV_SLOW};
  for (size_t m = 0; m < 3; m++)
    for (uint32_t age = 0; age < BLE_ADV_VENDOR_UNAUTHORISED_MS + 5000; age += 250) {
      ble_adv_inputs_t in = inputs(matter[m], BLE_VENDOR_UNPROVISIONED, 0xffffff00u + age);
      in.contested_connections = 1;
      in.contested_since_ms = 0xffffff00u;
      ble_adv_decision_t d = ble_adv_arbitrate(&in);
      assert(d.owner == (matter[m] == BLE_MATTER_ADV_IDLE ? BLE_ADV_NOBODY : BLE_ADV_MATTER));
      assert(!d.close_vendor);
      assert(d.close_contested == (age >= BLE_ADV_VENDOR_UNAUTHORISED_MS));
      assert(d.hold_ms == (d.close_contested ? 0 : BLE_ADV_VENDOR_UNAUTHORISED_MS - age));
    }
  /* Without one, nothing of the kind is closed. */
  ble_adv_inputs_t in = inputs(BLE_MATTER_ADV_IDLE, BLE_VENDOR_UNPROVISIONED, 1u << 30);
  assert(!ble_adv_arbitrate(&in).close_contested);
  /* The earlier of two deadlines is the one that is waited for. */
  in.contested_connections = 1;
  in.contested_since_ms = in.now_ms - 1000;
  in.vendor_connections = 1;
  in.vendor_connected_ms = in.now_ms - 4000;
  assert(ble_adv_arbitrate(&in).hold_ms == BLE_ADV_VENDOR_UNAUTHORISED_MS - 4000);
  in.vendor_connected_ms = in.now_ms - 500;
  assert(ble_adv_arbitrate(&in).hold_ms == BLE_ADV_VENDOR_UNAUTHORISED_MS - 1000);
}

int main(void) {
  classification();
  vendor_slice();
  nothing_to_offer_is_never_advertised();
  fast_matter_is_alone();
  slow_matter_alternates();
  vendor_alone_when_matter_is_idle();
  matter_connection_silences_the_vendor();
  one_vendor_session();
  contested_connection();
  puts("advertising arbiter tests passed");
  return 0;
}
