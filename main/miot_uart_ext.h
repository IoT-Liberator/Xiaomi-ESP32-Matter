#pragma once
/* The image's side of service 91 (docs/MIIO_EXTENSIONS.md, main/miot_ext.h): each call takes the
 * MIIO lock. Only in the image whose MCU runs this project's firmware (CONFIG_MCU_MIIO_EXT). */
#include "miot_ext.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Whether a fabric can still be added: the panel's request for a window is refused without room. */
void miot_uart_ext_set_fabric_room(bool (*room)(void));
/* A request of service 91 on behalf of a user, tag 1..MIOT_EXT_USER_MASK; its result comes back
 * through miot_uart_ext_take_result(). False unless the MCU is armed and the queue took it. */
bool miot_uart_ext_request(miot_operation_t op, const miot_property_t *values, size_t count,
                           uint32_t tag);
bool miot_uart_ext_take_result(miot_ext_result_t *out);
bool miot_uart_ext_take_curve(autocurve_report_t *out);
miot_ext_state_t miot_uart_ext_state(uint32_t *generation);
void miot_uart_ext_info(miot_ext_info_t *out);
/* The pairing code of an open window (NULL: hide it). */
void miot_uart_ext_pairing(const char *qr, const char *manual, uint16_t timeout_s);
/* Probe the MCU again: the curve heard nothing from it for too long. */
void miot_uart_ext_identify(uint16_t seconds);
void miot_uart_ext_restart(void);
/* A SET of siid:piid is queued or waits for its result. */
bool miot_uart_ext_set_pending(uint16_t siid, uint16_t piid);

#ifdef __cplusplus
}
#endif
