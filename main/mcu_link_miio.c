#include "mcu_link.h"
#include "purifier_wire.h"

#ifndef MIOT_HOST_TEST
#include "sdkconfig.h"
#endif
#if defined(CONFIG_MCU_MIIO_EXT)
#include "autocurve_link.h"
#include "mcu_port.h"
#include "miot_uart_ext.h"
#endif

#if !defined(CONFIG_MCU_MIIO_EXT) && defined(MIOT_EXT_HOST_TEST)
#include "miot_uart_ext.h"
#endif

#include <stdio.h>

/* The MCU link of every image: MIIO. Where the MCU runs this project's firmware
 * (CONFIG_MCU_MIIO_EXT) mcu_port.c owns the UART and starts the link, and the pairing code and the
 * panel's commissioning request go over service 91 (docs/MIIO_EXTENSIONS.md). */
#if defined(CONFIG_MCU_MIIO_EXT)
/* A power or mode command of the user ends a context switch or a start of the curve that has not
 * been sent (docs/AUTO_CURVE.md). */
static bool intent(bool queued) {
#if PURIFIER_WITH_MB3
  if (queued && !PURIFIER_COMPANION) {
    mcu_port_lock();
    autocurve_link_intent();
    mcu_port_unlock();
  }
#endif
  return queued;
}
#else
static bool intent(bool queued) { return queued; }
bool mcu_link_init(void) { return miot_map_init(); }
bool mcu_link_start(void) { return miot_uart_start(); }
#endif
void mcu_link_start_heartbeat(void) {
  /* The 13:9 keep-alive is only defined by the v17 dialect. */
  if (!PURIFIER_COMPANION)
    miot_uart_start_heartbeat();
}
void mcu_link_maintenance_blocked(bool blocked) { miot_uart_maintenance_blocked(blocked); }
bool mcu_link_desynchronized(void) { return miot_uart_desynchronized(); }
bool mcu_link_poll(void) { return miot_map_poll(); }
bool mcu_link_readback_healthy(void) { return miot_map_readback_healthy(); }
bool mcu_link_power_readback_ready(void) { return miot_map_power_readback_ready(); }
bool mcu_link_requests_pending(void) { return miot_uart_requests_pending(); }
bool mcu_link_mcu_version(char out[5]) { return miot_uart_mcu_version(out); }
bool mcu_link_set_power(bool on) { return intent(miot_map_apply_power(on)); }
bool mcu_link_set_mode(uint8_t mode) { return intent(miot_map_apply_mode(mode)); }
bool mcu_link_set_favorite_level(uint8_t level) {
  return intent(miot_map_apply_favorite_level(level));
}
bool mcu_link_set_child_lock(bool on) { return miot_map_set(PURIFIER_LOCK, on ? "true" : "false"); }
bool mcu_link_set_brightness(uint8_t level) {
  if (PURIFIER_MODERN) {
    if (level > 2)
      return false;
    level = 2 - level;
  }
  char value[8];
  snprintf(value, sizeof value, "%u", level);
  return miot_map_set(PURIFIER_BRIGHTNESS, value);
}
bool mcu_link_set_buzzer(bool on) { return miot_map_set(PURIFIER_BUZZER, on ? "true" : "false"); }
bool mcu_link_set_power_mode(bool on, uint8_t mode) {
  miot_property_t properties[] = {{PURIFIER_POWER, ""}, {PURIFIER_MODE, ""}};
  snprintf(properties[0].value, sizeof(properties[0].value), "%s", on ? "true" : "false");
  snprintf(properties[1].value, sizeof(properties[1].value), "%u", mode);
  return intent(miot_uart_request(MIOT_SET, properties, 2));
}
bool mcu_link_set_speed(uint8_t speed) {
  if (speed > PURIFIER_LEVELS)
    return false;
  if (!speed)
    return intent(miot_map_apply_power(false));
  miot_property_t p[3] = {{PURIFIER_POWER, "true"}, {PURIFIER_MODE, "2"}, {PURIFIER_FAVORITE, ""}};
  snprintf(p[2].value, sizeof(p[2].value), "%u", speed - 1u);
  return intent(miot_uart_request(MIOT_SET, p, 3));
}
bool mcu_link_set_network(const char *state) { return miot_uart_set_network(state); }
bool mcu_link_progress(int request) { return miot_uart_progress(request); }
#if defined(CONFIG_MCU_MIIO_EXT)
/* 91:20, to an armed MCU with the pairing capability only. */
void mcu_link_pairing(const char *qr, const char *manual, uint16_t timeout_s) {
  miot_uart_ext_pairing(qr, manual, timeout_s);
}
void mcu_link_set_fabric_room(bool (*room)(void)) { miot_uart_ext_set_fabric_room(room); }
#else
/* The stock MIIO protocol has no pairing-code message, and its MCU asks for no fabric. */
void mcu_link_pairing(const char *qr, const char *manual, uint16_t timeout_s) {
  (void)qr;
  (void)manual;
  (void)timeout_s;
}
void mcu_link_set_fabric_room(bool (*room)(void)) { (void)room; }
#endif
bool mcu_link_get(uint16_t siid, uint16_t piid, miot_mb3_value_t *value) {
  return miot_map_get(siid, piid, value);
}
bool mcu_link_property_at(size_t index, uint16_t *siid, uint16_t *piid, miot_mb3_value_t *value) {
  return miot_map_property_at(index, siid, piid, value);
}
int32_t mcu_link_refusal(miot_operation_t op, const miot_property_t *value) {
  return miot_map_refusal(op, value);
}
void mcu_link_diagnostics(miot_diagnostics_t *out) { miot_uart_get_diagnostics(out); }
bool mcu_link_schedule_lifecycle(miot_lifecycle_action_t action) {
  return miot_uart_schedule_lifecycle(action);
}
miot_lifecycle_action_t mcu_link_take_lifecycle(void) { return miot_uart_take_lifecycle(); }
void mcu_link_lifecycle_finished(void) { miot_uart_lifecycle_finished(); }
bool mcu_link_confirm_peer_reset(void) { return miot_uart_confirm_peer_reset(); }
bool mcu_link_begin_maintenance(void) { return miot_uart_begin_maintenance(); }
bool mcu_link_update_running(void) { return miot_uart_update_leased(); }
bool mcu_link_quiesce_for_maintenance(void) { return miot_uart_quiesce_for_maintenance(); }
static bool matches(const miot_property_t *p, uint16_t siid, uint16_t piid) {
  return p->siid == siid && p->piid == piid;
}

uint32_t mcu_link_request_tracked(miot_operation_t op, const miot_property_t *values,
                                  size_t count) {
  uint32_t ticket = miot_uart_request_tracked(op, values, count);
  bool power_or_mode =
      op == MIOT_ACTION && ticket && values && values[0].siid == (PURIFIER_MODERN ? 2 : 8);
  for (size_t i = 0; ticket && op == MIOT_SET && values && i < count; ++i)
    power_or_mode |= matches(&values[i], PURIFIER_POWER) || matches(&values[i], PURIFIER_MODE);
  (void)intent(power_or_mode);
  return ticket;
}
bool mcu_link_take_result(uint32_t ticket, miot_tracked_result_t *result) {
  return miot_uart_take_result(ticket, result);
}
void mcu_link_abandon_result(uint32_t ticket) { miot_uart_abandon_result(ticket); }

static purifier_sample_t sample(const miot_cache_entry_t *entry, uint32_t now) {
  miot_mb3_value_t v;
  purifier_sample_t result = {0};
  if (miot_map_decode_cached(entry, &v) && (uint32_t)(now - v.updated_ms) < 180000u) {
    result.valid = true;
    result.value = v.number;
  }
  return result;
}
void mcu_link_snapshot(purifier_snapshot_t *out) {
  if (!out)
    return;
  *out = (purifier_snapshot_t){0};
  miot_cache_entry_t entries[] = {
      {.property = {PURIFIER_POWER, ""}},       {.property = {PURIFIER_MODE, ""}},
      {.property = {PURIFIER_PRESET, ""}},      {.property = {PURIFIER_FAVORITE, ""}},
      {.property = {PURIFIER_PM25, ""}},        {.property = {PURIFIER_TEMPERATURE, ""}},
      {.property = {PURIFIER_HUMIDITY, ""}},    {.property = {PURIFIER_RPM, ""}},
      {.property = {PURIFIER_FILTER_LIFE, ""}}, {.property = {PURIFIER_FILTER_HOURS, ""}},
      {.property = {PURIFIER_LOCK, ""}},        {.property = {PURIFIER_BRIGHTNESS, ""}},
      {.property = {PURIFIER_FAULT, ""}},       {.property = {PURIFIER_DOOR, ""}}};
  miot_uart_snapshot(entries, sizeof(entries) / sizeof(entries[0]), &out->reference_ms,
                     &out->link_ok);
  out->power = sample(&entries[0], out->reference_ms);
  out->mode = sample(&entries[1], out->reference_ms);
  out->preset = sample(&entries[2], out->reference_ms);
  out->favorite = sample(&entries[3], out->reference_ms);
  out->favorite.valid &= out->favorite.value < PURIFIER_LEVELS; /* 15: a speed off the list */
  out->pm25 = sample(&entries[4], out->reference_ms);
  out->temperature = sample(&entries[5], out->reference_ms);
  out->humidity = sample(&entries[6], out->reference_ms);
  out->rpm = sample(&entries[7], out->reference_ms);
  out->filter_life = sample(&entries[8], out->reference_ms);
  out->filter_hours = sample(&entries[9], out->reference_ms);
  out->child_lock = sample(&entries[10], out->reference_ms);
  out->brightness = sample(&entries[11], out->reference_ms);
  /* The Matter bridge counts down from Bright. RPC reads retain the raw code. */
  if (PURIFIER_MODERN && out->brightness.valid)
    out->brightness.value = 2 - out->brightness.value;
  out->fault = sample(&entries[12], out->reference_ms);
  {
    /* Only declare an open door from a fresh reading of a supported contact. */
    purifier_sample_t door = sample(&entries[13], out->reference_ms);
    out->door_open = door.valid && door.value != 0;
  }
  if (out->fault.valid && PURIFIER_COMPANION) {
    if (out->fault.value == (PURIFIER_MODERN ? 1 : 3))
      out->pm25.valid = false;
    /* The original 4 and 4 Pro firmware reports humidity as 3. One sensor supplies both. */
    if (out->fault.value == (PURIFIER_MODERN ? 2 : 4) ||
        (PURIFIER_FILTER_TAG && out->fault.value == 3)) {
      out->temperature.valid = false;
      out->humidity.valid = false;
    }
  } else if (out->fault.valid) {
    if (out->fault.value == 3)
      out->pm25.valid = false;
    if (out->fault.value == 4)
      out->humidity.valid = false;
    if (out->fault.value == 5)
      out->temperature.valid = false;
  }
#if defined(CONFIG_MCU_MIIO_EXT) || defined(MIOT_EXT_HOST_TEST)
  {
    /* Our MCU also reports every active fault in 91:3 (docs/MIIO_EXTENSIONS.md): a failed
     * sensor invalidates all of its readings, whatever single fault code is reported. */
    miot_ext_info_t info;
    miot_uart_ext_info(&info);
    if (info.has_faults && (info.faults & (1u << 2))) /* PmSensor */
      out->pm25.valid = false;
    if (info.has_faults && (info.faults & (1u << 3))) { /* ThSensor */
      out->temperature.valid = false;
      out->humidity.valid = false;
    }
  }
#endif
}
