#pragma once
#include "miot_protocol.h"

/* Initialize before starting tasks. Public calls serialize access to the engine. */
bool miot_uart_init(const miot_callbacks_t *callbacks);
bool miot_uart_start(void);
bool miot_uart_request(miot_operation_t operation, const miot_property_t *properties, size_t count);
/* Input addresses, output cached lexical values (empty means absent). One generation
 * and its reference clock are captured under the same transport mutex. */
void miot_uart_snapshot(miot_cache_entry_t *values, size_t count, uint32_t *reference_ms,
                        bool *link_ok);
bool miot_uart_cached(uint16_t siid, uint16_t piid, miot_cache_entry_t *out);
void miot_uart_start_heartbeat(void);
bool miot_uart_set_network(const char *state);
/* The update steps (docs/UPDATE_PROGRESS.md), one entry point to keep the image small. `request`:
 * a step 0..100, or -1 for `updating` without one; within an update's maintenance lease it joins
 * the lease's `updating`, otherwise it starts a display that only MCU_PROGRESS_END ends. Either
 * way the network's own state is kept and shown after. MCU_PROGRESS_POLL changes nothing.
 * Returns true while a network state waits for the MCU's next poll; false for a request out of
 * range. */
#define MCU_PROGRESS_END (-2)
#define MCU_PROGRESS_POLL (-3)
bool miot_uart_progress(int request);
bool miot_uart_desynchronized(void);
/* The product and version numbers of the MCU's `ble_config set`; 0 and 0 until it sent one. */
void miot_uart_ble_config(uint16_t *product, uint16_t *version);
#ifdef MIOT_HOST_TEST
bool miot_uart_test_guard_armed(void);
void miot_uart_test_io(bool (*write)(void *, const char *, size_t), void *context);
void miot_uart_test_feed(const char *line, uint32_t now);
void miot_uart_test_tick(uint32_t now);
void miot_uart_test_time(uint32_t now);
void miot_uart_test_rx_loss(uint32_t now);
void miot_uart_test_peer_restart(uint32_t now);
void miot_uart_test_before_lock(void (*hook)(void));
#endif

bool miot_uart_requests_pending(void);
/* The MCU's `mcu_version` (four digits, as it announced itself); false until it has. */
bool miot_uart_mcu_version(char out[5]);

void miot_uart_maintenance_blocked(bool blocked);
bool miot_uart_schedule_lifecycle(miot_lifecycle_action_t action);
miot_lifecycle_action_t miot_uart_take_lifecycle(void);
/* Inbound `reboot` / `restore` tell this owner as well as the MIIO backend.
 * NULL keeps the backend-only path. The hook runs inside the MIIO feed, which
 * may already hold the port lock and the MIIO mutex: it must not take either,
 * and it must not call back into miot_uart_*. */
void miot_uart_set_lifecycle_hook(bool (*hook)(miot_lifecycle_action_t action,
                                               miot_lifecycle_phase_t phase, uint32_t now));
/* Operator assertion of an actual MCU reset, not an ESP-only restart. */
bool miot_uart_confirm_peer_reset(void);
void miot_uart_get_diagnostics(miot_diagnostics_t *out);

void miot_uart_lifecycle_finished(void);
bool miot_uart_begin_maintenance(void);
/* An update holds the maintenance lease: from a successful begin until the lease is released. A
 * trial image's block is not a lease (docs/SERVICE_LIFECYCLE.md, step 5). */
bool miot_uart_update_leased(void);

bool miot_uart_quiesce_for_maintenance(void);

/* One observed request at a time. Completion storage stays owned by this wrapper. */
typedef struct {
  miot_outcome_t outcome;
  int32_t status[MIOT_BATCH_MAX];
} miot_tracked_result_t;
uint32_t miot_uart_request_tracked(miot_operation_t op, const miot_property_t *values,
                                   size_t count);
bool miot_uart_take_result(uint32_t ticket, miot_tracked_result_t *result);
void miot_uart_abandon_result(uint32_t ticket);
/* Drop the tracked observer and any still queued request under the same mutex as
 * get_down. True if the peer is already handling it or reported success. */
bool miot_uart_cancel_tracked(uint32_t ticket);
