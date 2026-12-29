#pragma once
#include "air_bridge.h"

// The UART owner serializes all access. Only the MIIO poll path consumes air_next.
void air_restart(void);
void air_cancel_commands(void);
bool air_reprobe_needed(void);
void air_negotiate(uint32_t caps);
bool air_next(uint32_t now_ms, char *line, size_t capacity);
bool air_result(const char *line);
void air_timeout(void);
air_mode_t air_mode(void);
bool air_participate(bool enabled);
bool air_enabled(void);
bool air_present(uint8_t action, uint8_t slot);
void air_bind(uint8_t slot, uint8_t channels, const char *name, size_t length);
void air_unbind(uint8_t slot);
void air_report(uint8_t slot, uint8_t channel, air_state_t state, uint16_t value,
                uint32_t observed_ms, uint32_t lifetime_ms);
// Only a producer with physical sample identity may use this. Standard Matter has none.
void air_pair(uint8_t slot, uint16_t pm25, uint16_t pm10, uint32_t observed_ms,
              uint32_t lifetime_ms);
