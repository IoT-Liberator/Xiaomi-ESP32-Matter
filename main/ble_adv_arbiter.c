#include "ble_adv_arbiter.h"

ble_matter_adv_t ble_adv_classify_matter(bool active, uint16_t itvl_min, uint16_t fast_itvl_max) {
  if (!active)
    return BLE_MATTER_ADV_IDLE;
  return itvl_min <= fast_itvl_max ? BLE_MATTER_ADV_FAST : BLE_MATTER_ADV_SLOW;
}

uint32_t ble_adv_vendor_slice_ms(uint16_t matter_itvl_max) {
  uint32_t itvl_ms = ((uint32_t)matter_itvl_max * 5u + 7u) / 8u; /* 0.625 ms units, rounded up */
  uint32_t slice;
  if (itvl_ms >= BLE_ADV_MATTER_GAP_MAX_MS)
    return 0;
  slice = BLE_ADV_MATTER_GAP_MAX_MS - itvl_ms;
  if (slice > BLE_ADV_VENDOR_SLICE_MAX_MS)
    slice = BLE_ADV_VENDOR_SLICE_MAX_MS;
  return slice < BLE_ADV_VENDOR_SLICE_MIN_MS ? 0 : slice;
}

/* The earlier of two waits, where 0 means no wait at all. */
static uint32_t sooner(uint32_t a, uint32_t b) {
  if (a == 0)
    return b;
  return b != 0 && b < a ? b : a;
}

ble_adv_decision_t ble_adv_arbitrate(const ble_adv_inputs_t *in) {
  ble_adv_decision_t out = {BLE_ADV_NOBODY, 0, 0, false, false};
  bool vendor_free = in->vendor != BLE_VENDOR_NOTHING && in->vendor_connections == 0;
  uint32_t session_left = 0, contested_left = 0;

  if (in->vendor_connections != 0) {
    /* Unsigned subtraction: correct across the wrap of the millisecond clock. */
    uint32_t age = in->now_ms - in->vendor_connected_ms;
    if (in->matter_connections != 0 || in->vendor == BLE_VENDOR_NOTHING ||
        (!in->vendor_authorised && age >= BLE_ADV_VENDOR_UNAUTHORISED_MS))
      out.close_vendor = true;
    else if (!in->vendor_authorised)
      session_left = BLE_ADV_VENDOR_UNAUTHORISED_MS - age;
  }

  if (in->contested_connections != 0) {
    uint32_t age = in->now_ms - in->contested_since_ms;
    if (age >= BLE_ADV_VENDOR_UNAUTHORISED_MS)
      out.close_contested = true;
    else
      contested_left = BLE_ADV_VENDOR_UNAUTHORISED_MS - age;
  }

  if (in->matter_connections != 0 || in->contested_connections != 0) {
    /* Rule 1. Matter decides by itself whether it still advertises beside its connection. */
    out.owner = in->matter == BLE_MATTER_ADV_IDLE ? BLE_ADV_NOBODY : BLE_ADV_MATTER;
  } else if (in->matter == BLE_MATTER_ADV_FAST) {
    out.owner = BLE_ADV_MATTER; /* Rule 2. */
  } else if (in->matter == BLE_MATTER_ADV_SLOW) {
    uint32_t vendor_slice = ble_adv_vendor_slice_ms(in->matter_itvl_max);
    out.owner = BLE_ADV_MATTER;
    if (vendor_free && in->vendor == BLE_VENDOR_UNPROVISIONED && vendor_slice != 0) {
      /* Rule 3. The cycle starts with Matter's slice at the moment Matter asked. */
      uint32_t phase =
          (in->now_ms - in->matter_since_ms) % (BLE_ADV_MATTER_SLICE_MS + vendor_slice);
      if (phase < BLE_ADV_MATTER_SLICE_MS) {
        out.hold_ms = BLE_ADV_MATTER_SLICE_MS - phase;
      } else {
        out.owner = BLE_ADV_VENDOR;
        out.itvl = BLE_ADV_VENDOR_SLICE_ITVL;
        out.hold_ms = BLE_ADV_MATTER_SLICE_MS + vendor_slice - phase;
      }
    }
  } else if (vendor_free) {
    out.owner = BLE_ADV_VENDOR; /* Rule 4. */
    out.itvl = in->vendor == BLE_VENDOR_PROVISIONED ? BLE_ADV_VENDOR_PROVISIONED_ITVL
                                                    : BLE_ADV_VENDOR_UNPROVISIONED_ITVL;
  }
  out.hold_ms = sooner(sooner(out.hold_ms, session_left), contested_left);
  return out;
}
