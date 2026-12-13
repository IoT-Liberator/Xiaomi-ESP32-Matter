#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
  RVC_WDT_UART = 1u,
  RVC_WDT_IDLE = 2u,
  RVC_WDT_ROBOT = 4u,
  RVC_WDT_CHIP = 8u,
  RVC_WDT_UNKNOWN = 128u,
};

typedef struct {
  uint32_t tasks;
  uint32_t age_ms;
  uint32_t timeout_ms;
} rvc_watchdog_report_t;

// The previous reset only. Zeroes mean no matching RTC record.
rvc_watchdog_report_t rvc_watchdog_last(void);
void rvc_watchdog_boot(void);
void rvc_watchdog_uart_progress(void);
void rvc_watchdog_start(void);
void rvc_watchdog_robot_progress(void);
void rvc_watchdog_chip_progress(void);

#ifdef __cplusplus
}
#endif
