#pragma once

/* MCU link. Every image speaks MIIO (mcu_link_miio.c); where the MCU runs this project's firmware
 * also the extensions of docs/MIIO_EXTENSIONS.md. */

#include "miot_map_3h.h"
#include "purifier_sample.h"

#ifdef __cplusplus
extern "C" {
#endif

bool mcu_link_init(void);
bool mcu_link_start(void);
void mcu_link_start_heartbeat(void);
void mcu_link_maintenance_blocked(bool blocked);
bool mcu_link_desynchronized(void);
bool mcu_link_poll(void);
bool mcu_link_readback_healthy(void);
bool mcu_link_power_readback_ready(void);
bool mcu_link_requests_pending(void);
/* The MCU's version as it announced it on MIIO (`mcu_version`, four digits); false until then. */
bool mcu_link_mcu_version(char out[5]);
void mcu_link_snapshot(purifier_snapshot_t *out);
bool mcu_link_set_power(bool on);
bool mcu_link_set_mode(uint8_t mode);
bool mcu_link_set_favorite_level(uint8_t level);
bool mcu_link_set_child_lock(bool on);
bool mcu_link_set_brightness(uint8_t level);
bool mcu_link_set_buzzer(bool on);
bool mcu_link_set_power_mode(bool on, uint8_t mode);
bool mcu_link_set_speed(uint8_t speed);
bool mcu_link_set_network(const char *state);
/* The update steps of docs/UPDATE_PROGRESS.md over MIIO only, as miot_uart_progress(): a step
 * 0..100 (-1: none), MCU_PROGRESS_END or MCU_PROGRESS_POLL. True while the MCU has not polled
 * the last state. */
#define MCU_PROGRESS_END (-2)
#define MCU_PROGRESS_POLL (-3)
bool mcu_link_progress(int request);
bool mcu_link_get(uint16_t siid, uint16_t piid, miot_mb3_value_t *value);
bool mcu_link_property_at(size_t index, uint16_t *siid, uint16_t *piid, miot_mb3_value_t *value);
/* 0 when the link carries a LAN request for this property or action to the MCU, otherwise the
 * per-item code the stock controller would have answered (docs/MIIO_LAN.md, "Properties"). */
int32_t mcu_link_refusal(miot_operation_t op, const miot_property_t *value);
void mcu_link_diagnostics(miot_diagnostics_t *out);
bool mcu_link_schedule_lifecycle(miot_lifecycle_action_t action);
/* The pairing code on the MCU's panel while the commissioning window is open (91:20):
 * `qr` and `manual` to show it for at most timeout_s; NULL with a timeout for a timer alone (an
 * admin's window, whose code the unit does not know); NULL with 0 to hide either. */
void mcu_link_pairing(const char *qr, const char *manual, uint16_t timeout_s);
/* Whether a fabric can still be added: an MCU's request for a commissioning window is refused
 * without room. */
void mcu_link_set_fabric_room(bool (*room)(void));
miot_lifecycle_action_t mcu_link_take_lifecycle(void);
void mcu_link_lifecycle_finished(void);
bool mcu_link_confirm_peer_reset(void);
bool mcu_link_begin_maintenance(void);
/* An update (ESP32, Matter or MCU) holds the maintenance lease. */
bool mcu_link_update_running(void);
bool mcu_link_quiesce_for_maintenance(void);
uint32_t mcu_link_request_tracked(miot_operation_t op, const miot_property_t *values, size_t count);
bool mcu_link_take_result(uint32_t ticket, miot_tracked_result_t *result);
/* The caller stopped waiting. A later completion of this ticket is discarded. */
void mcu_link_abandon_result(uint32_t ticket);

#ifdef __cplusplus
}
#endif
