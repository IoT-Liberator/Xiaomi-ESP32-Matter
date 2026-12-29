#pragma once

#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#if defined(CONFIG_MCU_MIIO_EXT) || defined(MIOT_EXT_HOST_TEST)
#define MIOT_PRIVATE_AIR 1
#endif
#include "miot_lifecycle.h"
#include "miot_product.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Limits include neither the C terminator nor, for VALUE, any wire separator. */
#define MIOT_LINE_MAX 511
#define MIOT_VALUE_MAX 127
#define MIOT_BATCH_MAX 8
/* The status given to an element of a GET whose value the map refused (out of its range). */
#define MIOT_VALUE_REFUSED (-4005)
#define MIOT_REPORT_MAX 21
#define MIOT_QUEUE_MAX 8
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
/* All 23 readable MCU properties and the map report. Local identity and
 * event arguments do not occupy cache entries (robot/main/rvc_spec.c). */
#define MIOT_CACHE_MAX 24
#else
#define MIOT_CACHE_MAX 64
#endif
#define MIOT_RPC_MS 4000u
/* After a SET or ACTION expired: how long its ids stay off the line. Half a budget, so that a
 * request to them queued meanwhile (the read of an expired setting included) still has time. */
#define MIOT_QUARANTINE_MS 2000u
#define MIOT_HEARTBEAT_MS 60000u

typedef struct {
  uint16_t siid;
  uint16_t piid;
  char value[MIOT_VALUE_MAX + 1]; /* JSON scalar spelling, including string quotes. */
} miot_property_t;

static inline bool miot_private_air(const miot_property_t *p) {
  return p->siid == 91 && p->piid >= 50 && p->piid <= 59;
}

typedef enum { MIOT_GET, MIOT_SET, MIOT_ACTION } miot_operation_t;
typedef enum {
  MIOT_DONE,
  MIOT_REJECTED,
  MIOT_EXPIRED,
  MIOT_IO_ERROR,
  MIOT_CANCELLED
} miot_outcome_t;
typedef struct {
  miot_operation_t operation;
  size_t count;
  /* ACTION: one SIID/AIID, no input args. Only SET carries values: the engine keeps none for
   * GET and ACTION, and reports those requests back with empty values. */
  miot_property_t properties[MIOT_BATCH_MAX];
  uint32_t created_ms;
  uint32_t completion_id; /* Local observer only; never serialized onto UART. */
  /* Set by the engine for the completion callback: the request went onto the wire. An expired
   * request without it is one the MCU never saw. */
  bool sent;
} miot_request_t;

typedef enum {
  MIOT_FAULT_NONE,
  MIOT_FAULT_TIMEOUT,
  MIOT_FAULT_TX,
  MIOT_FAULT_RX_ACTIVE,
  MIOT_FAULT_REMOTE,
  MIOT_FAULT_RETAINED
} miot_fault_reason_t;
typedef struct {
#ifdef MIOT_UART_STATS
  /* No wire text, property values or identity fields. Updated under the UART lock. */
  uint32_t rx_lines, tx_lines, polls, reports, events, completions;
  uint32_t fifo_overflow, buffer_full, parity_errors, frame_errors, breaks;
  uint16_t last_siid, last_iid;
  miot_operation_t last_op;
  miot_outcome_t last_outcome;
#elif defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
  /* The robot can distinguish an unconnected module from a slow first read. */
  uint32_t polls;
#endif
  uint32_t malformed_lines, denied_lifecycle, expired_requests, rejected_requests;
  /* GETs abandoned at their deadline without the latch (docs/MIOT_PROTOCOL.md). */
  uint32_t abandoned_reads;
  /* SETs and ACTIONs expired at their deadline, as stock, and late answers dropped for them. */
  uint32_t expired_writes, late_results;
  /* Well-formed values outside the map's range, dropped from their line (docs/MIOT_PROTOCOL.md). */
  uint32_t refused_values;
  uint32_t rx_errors, recoveries, last_readback_ms;
  uint32_t reference_ms; /* UART wrapper captures this with diagnostics under its lock. */
  miot_fault_reason_t fault;
  uint8_t state; /* 0 ready, 1 awaiting readback, 2 ambiguous/quarantined */
  uint8_t queue_depth;
  uint8_t update_refused; /* `mcu_boot fail` of an Elite, wrapping */
  bool readback_seen;
  /* The MCU announced itself (`model`, `ble_config set`, `mcu_version`) and has not polled
   * since: it is starting. */
  bool peer_starting;
} miot_diagnostics_t;
typedef struct {
  void *context;
  /* Called synchronously. Transport must accept the entire reply or return false. */
  bool (*write)(void *context, const char *bytes, size_t length);
  bool (*validate)(void *context, const miot_property_t *property);
  /* Optional. False keeps a write the MCU took out of the cache: the property reads back a
   * measurement (the fan's rpm), not the value written. */
  bool (*set_is_value)(void *context, const miot_property_t *property);
  bool (*validate_request)(void *context, miot_operation_t operation,
                           const miot_property_t *property);
  void (*property)(void *context, const miot_property_t *property);
  /* True answers the event `ok`, false `error` (docs/MIIO_EXTENSIONS.md section 6). */
  bool (*event)(void *context, uint16_t siid, uint16_t eiid, const miot_property_t *arguments,
                size_t count);
  void (*complete)(void *context, const miot_request_t *request, miot_outcome_t outcome,
                   const int32_t *status);
  /* Optional read-only clock reply. Return false to send the unsynchronized value 0. */
  bool (*time)(void *context, bool posix, char *reply, size_t capacity);
  bool (*lifecycle)(void *context, miot_lifecycle_action_t action, miot_lifecycle_phase_t phase);
  void (*session_reset)(void *context);
  bool (*recovery_ready)(void *context, const miot_request_t *request, const int32_t *status);
  /* Optional. The MCU's `model` line was accepted: the MCU (re)started. */
  void (*identity)(void *context);
#ifdef MIOT_PRIVATE_AIR
  bool (*allow_air)(void);
#endif
} miot_callbacks_t;

typedef struct {
  miot_property_t property;
  uint32_t updated_ms;
} miot_cache_entry_t;

/* A request while it waits in the queue. An accepted request fits one wire line, so the values
 * of its properties, stored back to back with their terminators, fit MIOT_QUEUE_TEXT_MAX bytes:
 * the line is `down set_properties` (19 characters) followed, for every property, by at least
 * ` S P ` (5 characters) and the value. GET and ACTION put no value on the wire and keep none. */
#define MIOT_QUEUE_TEXT_MAX (MIOT_LINE_MAX - 19 - 4)
typedef struct {
  uint8_t operation; /* miot_operation_t */
  uint8_t count;
  uint16_t siid[MIOT_BATCH_MAX];
  uint16_t piid[MIOT_BATCH_MAX];
  uint32_t created_ms;
  uint32_t completion_id;
  char text[MIOT_QUEUE_TEXT_MAX];
} miot_queued_t;

typedef struct {
  miot_callbacks_t callbacks;
  char rx[MIOT_LINE_MAX + 1];
  size_t rx_length;
  bool discard;
  uint32_t last_rx_ms;
  miot_queued_t queue[MIOT_QUEUE_MAX];
  size_t queue_count;
  miot_request_t pending;
  bool active;
#ifdef MIOT_PRIVATE_AIR
  bool air_active, air_turn;
#endif
  /* No wire transaction IDs: after an ambiguous failure, remain read-only until reset. */
  bool desynchronized;
  bool readback_required;
  miot_diagnostics_t diagnostics;
  bool sent_any;
  uint32_t last_send_ms;
  miot_cache_entry_t cache[MIOT_CACHE_MAX];
  size_t cache_count;
  bool heartbeat_enabled;
  uint32_t heartbeat_ms;
  bool network_dirty;
  char network[10];
  /* With `updating`: the step 0..100 sent after it (docs/UPDATE_PROGRESS.md); -1: none. */
  int8_t progress;
  char model[32];
  char mcu_version[5];
  uint8_t model_polls; /* polls while the model is unknown (PURIFIER_UNIFIED) */
  /* `down MIIO_mcu_version_req` went out once: after a restart of the ESP32 alone the MCU does
   * not announce its version again by itself. */
  bool version_asked;
  char mac[13];
  uint16_t ble_product;
  uint16_t ble_version;
  uint32_t malformed_lines;
  uint32_t denied_lifecycle;
  /* The last SET or ACTION that expired unanswered (docs/MIOT_PROTOCOL.md): until
   * quarantine_until no request touching its ids goes on the line, so a late answer to it
   * cannot be taken for a new one's. */
  bool quarantine;
  uint32_t quarantine_until;
  miot_queued_t expired;
} miot_protocol_t;

/* All calls for an instance must be serialized. Callbacks must not call its public API. */
void miot_protocol_init(miot_protocol_t *protocol, const miot_callbacks_t *callbacks,
                        const char *mac, uint32_t now_ms);
/* Returns how many bytes were consumed: always length. An `mlink` offer of an older MCU build is
 * an unknown verb and gets `error`, which keeps that MCU on MIIO. */
size_t miot_protocol_feed(miot_protocol_t *protocol, const uint8_t *bytes, size_t length,
                          uint32_t now_ms);
void miot_protocol_tick(miot_protocol_t *protocol, uint32_t now_ms);
bool miot_protocol_enqueue(miot_protocol_t *protocol, miot_operation_t operation,
                           const miot_property_t *properties, size_t count, uint32_t now_ms);
void miot_protocol_heartbeat(miot_protocol_t *protocol, bool enabled, uint32_t now_ms);
/* True for one of the six stock network tokens. */
bool miot_protocol_network_token(const char *state);
bool miot_protocol_network(miot_protocol_t *protocol, const char *state);
/* `updating` with a step 0..100 (`down MIIO_net_change updating <step>`), or without one for -1.
 * Anything else is refused. */
bool miot_protocol_progress(miot_protocol_t *protocol, int progress);
const miot_cache_entry_t *miot_protocol_cached(const miot_protocol_t *protocol, uint16_t siid,
                                               uint16_t piid);
bool miot_scalar_valid(const char *value);

/* RX loss with no outstanding RPC is recoverable after fresh readback. */
void miot_protocol_rx_loss(miot_protocol_t *protocol, uint32_t now);
/* Only after an independently confirmed MCU reset; never a quiet-time heuristic. */
void miot_protocol_peer_reset(miot_protocol_t *protocol, uint32_t now);
void miot_protocol_diagnostics(const miot_protocol_t *protocol, miot_diagnostics_t *out);

/* A request of the engine's owner: not subject to validate_request (service 91 of
 * docs/MIIO_EXTENSIONS.md is not in the public schema). */
bool miot_protocol_enqueue_internal(miot_protocol_t *protocol, miot_operation_t operation,
                                    const miot_property_t *properties, size_t count,
                                    uint32_t now_ms, uint32_t completion_id);
/* A SET of siid:piid is queued or waits for its result. */
bool miot_protocol_set_pending(const miot_protocol_t *protocol, uint16_t siid, uint16_t piid);
bool miot_protocol_enqueue_tracked(miot_protocol_t *protocol, miot_operation_t operation,
                                   const miot_property_t *properties, size_t count, uint32_t now_ms,
                                   uint32_t completion_id);
