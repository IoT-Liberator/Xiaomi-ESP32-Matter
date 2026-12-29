#pragma once
#include "air_wire.h"
void air_sources_reopen(void);
bool air_sources_exhausted(void);
bool air_remove_next(air_packet_t *p);
bool air_register_next(air_packet_t *p);
bool air_observe_next(air_packet_t *p, uint32_t now);
bool air_registered(uint8_t slot, uint16_t *id);
void air_sources_expire(uint32_t now);
bool air_initial_pending(void);
