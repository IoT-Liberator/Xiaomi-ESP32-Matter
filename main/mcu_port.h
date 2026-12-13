#pragma once
/* The owner of the MCU UART in the image whose MCU runs this project's firmware
 * (CONFIG_MCU_MIIO_EXT): the MIIO engine has it, except for the time of an MCU update, when the
 * update sender has it (stm32_update_link.h). Its task also runs the Auto curve over service 91
 * (autocurve_link.h). An image for a stock MCU has none of this: miot_uart.c owns the UART. */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The port lock, for the curve state the Matter task changes. Recursive. Taken before the MIIO
 * lock, never inside it. */
void mcu_port_lock(void);
void mcu_port_unlock(void);
/* The port's clock, in ms. */
uint64_t mcu_port_now_ms(void);
/* A power or mode write (2:2, 2:5) is queued or waits for its result. */
bool mcu_port_mutation_pending(void);
/* The power and mode action of a schedule rule without the curve: power off, or power on and the
 * mode in one write; nothing queued at or after `expires` (port clock). */
bool mcu_port_program(bool on, uint8_t mode, uint64_t expires);

#ifdef __cplusplus
}
#endif
