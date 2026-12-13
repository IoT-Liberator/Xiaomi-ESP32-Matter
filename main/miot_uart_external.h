#pragma once

/*
 * UART is owned by mcu_port.c when CONFIG_MCU_MIIO_EXT is set: it hands the UART to the MCU
 * update sender and takes it back. These calls are the MIIO engine's side of that arrangement.
 * Each one takes the MIIO lock.
 */

#include <stddef.h>
#include <stdint.h>

/* write_line stops accepting once this many reply bytes are queued. */
#define MIOT_UART_TX_CAP 2048u

size_t miot_uart_feed(const uint8_t *bytes, size_t length, uint32_t now);
size_t miot_uart_take_tx(uint8_t *out, size_t cap);
void miot_uart_note_tx_fail(void);
void miot_uart_on_rx_loss(uint32_t now);
void miot_uart_on_peer_restart(uint32_t now);
void miot_uart_pump(uint32_t now);
int miot_uart_take_flush(void);
