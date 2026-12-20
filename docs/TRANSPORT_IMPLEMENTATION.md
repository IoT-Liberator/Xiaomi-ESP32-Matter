# UART implementation guide

The ESP32 uses one MIoT ASCII engine for the five purifier profiles and
MJSTG1. Each image selects its model at build time. The [wire contract](MIOT_PROTOCOL.md)
covers framing, queue limits, deadlines, readback and recovery.

## From a Matter request to the appliance

For example, on a 3H a request for speed 6 follows this path.

1. [Fan Control](../main/matter_runtime.cpp) and the [Matter bridge](../main/matter_bridge.c)
   translate the user's request to a purifier speed.
2. [The purifier link](../main/mcu_link_miio.c) queues power on, Favorite
   mode and index 5. Queue admission means the request is waiting for
   the next eligible MCU poll.
3. [The protocol engine](../main/miot_protocol.c) answers `get_down` with
   `down set_properties 2 2 true 2 5 2 10 10 5`. It matches each result
   to its service and property IDs.
4. An accepted SET can refresh a cached setpoint. A later report or GET
   supplies the measured motor speed. [Matter reporting](../main/matter_runtime.cpp)
   uses those values with their timestamps and availability.

The [MJSTG1 link](../robot/main/robot_link.c) supplies its own poll schedule
and sequenced actions. The [RVC mapping](../robot/docs/RVC_MAPPING.md)
describes which robot states and commands reach Matter.

## Source and test map

| Responsibility | Implementation | Focused tests |
| --- | --- | --- |
| Line handling, request order, deadlines and cache | [Engine](../main/miot_protocol.c) and [limits](../main/miot_protocol.h) | [Parser and queue](../tests/miot_uart_parser_test.c) |
| UART ownership and synchronization | [Wrapper](../main/miot_uart.c) and [purifier port](../main/mcu_port.c) | [Purifier wire fixtures](../tests/purifier_wire_test.c) |
| Purifier model selection and sampling | [Profile](../main/purifier_profile.h), [IDs](../main/purifier_wire.h), [map](../main/miot_map_3h.c) | [3H map](../tests/miot_map_3h_test.c) |
| MCU extensions | [Service 91](../main/miot_ext.c) | [Probe and extensions](../tests/miot_ext_test.c) |
| 3H controller update | [Job](../main/stm32_update_job.cpp), [handover](../main/stm32_update_link.c), [sender](../main/stm32_update_sender.c) | [Link](../tests/stm32_update_link_test.c), [sender](../tests/stm32_update_sender_test.c) |
| Reboot and reset | [Lifecycle](../main/miot_lifecycle.c), [Matter integration](../main/matter_lifecycle.cpp) | [Admission and timing](../tests/miot_lifecycle_test.c) |
| MJSTG1 controls and telemetry | [Robot profile](../robot/main/rvc_spec.c), [product adapter](../products/mijia.vacuum.v2/application.c) | [Robot RPCs](../tests/rvc_miot_rpc_test.cpp) |

## Ownership and diagnostics

With `CONFIG_MCU_MIIO_EXT`, the purifier port owns the UART. It feeds the
same parser as the builds that use the UART wrapper directly. On 3H the
port also coordinates the [MCU bootloader transfer](MCU_UPDATE.md) with
ordinary polling. Other purifier builds omit that transfer path.

The engine uses caller-owned storage. The wrapper serializes parser input,
ticks, resets, queue changes and cache reads. Completion callbacks borrow
their arguments for the duration of the call. A callback that needs data
later copies it before returning.

Use `abandoned_reads` for unanswered GETs, `expired_writes` for unanswered
SETs and ACTIONs, `refused_values` for samples outside the selected profile
and `late_results` for replies rejected during the hold interval.
[Recovery](LIFECYCLE_RECOVERY.md) distinguishes those outcomes from a
latched transport fault.

See [validation](VALIDATION.md) for test entry points and [hardware
checks](HIL_TESTING.md) for observations that require an appliance.
