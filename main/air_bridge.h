#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#ifdef __cplusplus
extern "C" {
#endif
// External Air v1. The channel number is also its bit position in a source mask.
typedef enum {
  AIR_PM25 = 0,
  AIR_PM1 = 1,
  AIR_PM10 = 2,
  AIR_TVOC = 3,
  AIR_TEMPERATURE = 4,
  AIR_HUMIDITY = 5,
  AIR_CHANNELS
} air_channel_t;
enum { AIR_SLOTS = 8, AIR_ALL_CHANNELS = (1u << AIR_CHANNELS) - 1 };

typedef enum { AIR_VALID = 1, AIR_NULL, AIR_INVALID } air_state_t;
typedef enum { AIR_PENDING, AIR_LOCAL_ONLY, AIR_COOPERATIVE } air_mode_t;

#if defined(ESP_PLATFORM) && !CONFIG_MCU_MIIO_EXT && defined(__cplusplus)
// Stock-only builds have no transport for external observations.
static inline air_mode_t air_bridge_mode() { return AIR_LOCAL_ONLY; }
static inline bool air_bridge_enabled() { return false; }
static inline bool air_bridge_participate(bool) { return false; }
static inline void air_bridge_reset() {}
static inline void air_bridge_cancel_commands() {}
static inline void air_bridge_bind(uint8_t, uint8_t, const char *, size_t) {}
static inline void air_bridge_unbind(uint8_t) {}
static inline void air_bridge_report(uint8_t, uint8_t, air_state_t, uint16_t, uint32_t, uint32_t) {}
#else
// Matter task -> MIIO lock. Slots are local to the subscription owner, never UART identities.
void air_bridge_bind(uint8_t slot, uint8_t channels, const char *name, size_t length);
void air_bridge_unbind(uint8_t slot);
void air_bridge_report(uint8_t slot, uint8_t channel, air_state_t state, uint16_t value,
                       uint32_t observed_ms, uint32_t lifetime_ms);
air_mode_t air_bridge_mode(void);
bool air_bridge_participate(bool enabled);
bool air_bridge_enabled(void);
bool air_bridge_present(uint8_t action, uint8_t slot);
void air_bridge_reset(void);
void air_bridge_cancel_commands(void);
#endif
#ifdef __cplusplus
}
#endif
