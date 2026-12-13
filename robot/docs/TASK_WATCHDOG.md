# Task watchdogs on the MJSTG1 Wi-Fi board

The ESP32 restarts when a monitored task stops making progress. A quiet
Amicro, an absent controller, a disconnected station and an offline cloud
are all valid operating states. No peer needs to answer to feed a watchdog.

| Task | Limit | Evidence of progress | Mechanism |
| --- | ---: | --- | --- |
| miot_ascii | 10 s | Completed a UART service pass, including the protocol tick and mutex release | ESP-IDF TWDT |
| IDLE0 | 10 s | CPU0 reached its idle hook | ESP-IDF TWDT |
| robot | 60 s | Finished a poll, with an extra checkpoint after a LAN batch before cloud work | Dedicated one-shot timer |
| CHIP | 60 s | Dispatched a one-second Matter system timer on its own event loop | Dedicated one-shot timer |

The robot [configuration](../sdkconfig.defaults) enables the task watchdog
at startup and selects panic with automatic reboot. IDF monitors IDLE0.
The [UART worker](../../main/miot_uart.c) subscribes itself when it starts.
Its ordinary 20 ms queue timeout still lets it advance without a single
byte. A stuck mutex or parser prevents its feed. Both subscribers must
report to renew the shared hardware timer. The interrupt watchdog remains
independent.

IDF has one global task timeout. A pass through DNS, TLS or a batch of
synchronous MIoT cache misses can exceed the UART budget. Commissioning
and flash operations can also take time on the CHIP thread. After Matter
startup the [product](../main/matter_rvc.cpp) arms two independent
[deadlines](../main/rvc_watchdog.c). Each task renews only its own timer.
Expiry on the ESP timer task calls the system panic handler. A tardy task
also checks its own deadline before renewing. Timer dispatch and the panic
handler add latency to the nominal limits.

This covers the four paths listed above. The slower timers depend on the
ESP timer service. The transient miIO OTA worker keeps its own transfer
deadlines. Neither an MCU failure nor power loss can be diagnosed solely
from the ESP32 task watchdogs. No MCU state or firmware is changed.

## Reading the previous reset

On a watchdog trigger the firmware writes one small record to retained RTC
memory. The hardware watchdog hook uses aligned RAM accesses and an IRAM
clock read. For the shared timer it checks the last independent UART and
idle timestamps. The mask identifies overdue progress, without claiming
that a particular task caused the stall.

| Mask | Meaning |
| ---: | --- |
| 0 | No matching record |
| 1 | UART worker overdue |
| 2 | IDLE0 overdue |
| 3 | Both overdue |
| 4 | Robot application timer expired |
| 8 | CHIP event-loop timer expired |
| 128 | Hardware task watchdog fired without enough timing evidence |

The next boot consumes the RTC record once. Its commit marker, check word,
mask, timeout and IDF reset reason must match. Hardware task watchdogs
expect ESP_RST_TASK_WDT. The two software deadlines expect ESP_RST_PANIC.
An unrelated power-on, brownout, interrupt watchdog or ordinary restart
discards it. The record is best effort across resets and has no flash copy.

For FULL OTA builds the linker keeps the existing MIoT in-flight guard
and boot-health record first in RTC memory. When comparing a new release
with 0.8.1, the map should show the guard at offset 0 and boot health at
offset 4 in .rtc_noinit. The new 20-byte watchdog record starts at offset
32. Keeping the original offsets also matters when rolling back.

A valid report adds one J1 line after the ordinary reset reason, for example

~~~text
RVC-B9 watchdog tasks=3 age_ms=10003 timeout_ms=10000
~~~

The age is the oldest overdue heartbeat, or zero when unknown.
The C getter rvc_watchdog_last() returns the same three values throughout
this boot and zeroes if no record matched.

## Host regression

Run bash robot/tests/run.sh from the repository root. The host test
injects the hardware interrupt and drives the real attribution and timeout
code with a virtual clock. It covers both fast subscribers independently
and together, clock wrap, five minutes of polls without peers, both slow
deadlines, delayed timer dispatch, malformed records and unrelated resets.
The host fixture cannot establish hardware interrupt timing, actual RTC
retention or a successful ESP32 reboot.
