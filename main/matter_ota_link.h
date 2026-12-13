#pragma once
// Matter and authenticated miIO share one ESP32 update lease. The robot only
// drains its normal UART traffic. It has no 3H panel or MCU image transport.
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
#define OTA_HAS_PANEL 0
extern "C" {
#include "miot_uart.h"
}
namespace ota_link {
inline bool begin() { return miot_uart_begin_maintenance(); }
inline bool quiesce() { return miot_uart_quiesce_for_maintenance(); }
inline void release() { miot_uart_maintenance_blocked(false); }
} // namespace ota_link
#else
#define OTA_HAS_PANEL 1
#ifndef MIOT_HOST_TEST
extern "C" {
#include "mcu_link.h"
}
#endif
#include "update_progress.h"
namespace ota_link {
inline bool begin() { return mcu_link_begin_maintenance(); }
inline bool quiesce() { return mcu_link_quiesce_for_maintenance(); }
inline void release() { mcu_link_maintenance_blocked(false); }
} // namespace ota_link
#endif
