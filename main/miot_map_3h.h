#pragma once
#include "miot_uart.h"

typedef enum { MB3_BOOL, MB3_INTEGER, MB3_NUMBER, MB3_STRING } miot_mb3_type_t;
typedef struct {
  miot_mb3_type_t type;
  double number;
  char lexical[MIOT_VALUE_MAX + 1];
  uint32_t updated_ms;
  uint32_t reference_ms; /* get/property_at capture this with the entry under the UART lock. */
} miot_mb3_value_t;

/* Enumeration of the canonical supported schema; no parallel protocol map. */
size_t miot_map_property_count(void);
bool miot_map_property_at(size_t index, uint16_t *siid, uint16_t *piid, miot_mb3_value_t *value);
bool miot_map_init(void);
/* Receiver of the MCU's event occurrences, set once. Called from the UART engine's callback:
 * it must return at once, must not call the UART API and must not keep the pointers. */
typedef void (*miot_map_event_sink_t)(void *context, uint16_t siid, uint16_t eiid,
                                      const miot_property_t *arguments, size_t count);
void miot_map_set_event_sink(miot_map_event_sink_t sink, void *context);
bool miot_map_apply_power(bool on);
bool miot_map_apply_favorite_level(uint8_t level);
bool miot_map_apply_mode(uint8_t mode);
bool miot_map_set(uint16_t siid, uint16_t piid, const char *lexical);
bool miot_map_decode_cached(const miot_cache_entry_t *entry, miot_mb3_value_t *value);
bool miot_map_get(uint16_t siid, uint16_t piid, miot_mb3_value_t *value);
/* Bounded periodic snapshot; run from the application task, never an engine callback. */
bool miot_map_poll(void);

/* True only after a successfully matched core GET response in this boot. */
bool miot_map_readback_healthy(void);

/* Toggle requires a matched power GET after the last SET, with an idle transport. */
bool miot_map_power_readback_ready(void);

/* The MIIO link relays every LAN read, write and action to the MCU, which answers each with its
 * own code, as the stock module does. 0 when the request can go on the line; -4005 for a write
 * whose value cannot be spelled there. */
int32_t miot_map_refusal(miot_operation_t op, const miot_property_t *value);
