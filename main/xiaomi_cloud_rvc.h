#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* UART producer. Only notifications without a payload are eligible. */
void xiaomi_cloud_rvc_event(uint16_t siid, uint16_t eiid);
#ifdef __cplusplus
}
#endif
