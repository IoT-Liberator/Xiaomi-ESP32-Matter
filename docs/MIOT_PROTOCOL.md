# MIoT ASCII transport

The [six ESP32 profiles](PRODUCTS.md) exchange commands and reports with a local
appliance controller over UART. The ESP32 translates selected controls and readings
into [Matter features](MATTER_FEATURES.md) or [robot features](../robot/docs/RVC_MAPPING.md).
An MCU property, action or event has no automatic equivalent in Matter.
[miIO LAN](MIIO_LAN.md) and [Xiaomi Cloud](XIAOMI_CLOUD.md) share the same transport
when enabled. See the [module map](TRANSPORT_IMPLEMENTATION.md) for source and tests.

## Transport

UART1 uses GPIO17 for TX and GPIO16 for RX, 115200-8N1 with no flow control.
Lines end in CR. The parser accepts 511 text bytes plus CR, ignores LF, skips
leading spaces and handles backspace and DEL. An invalid byte, an overlong line
or a 1,000 ms partial-line timeout discards input through the next CR.

A line holds up to 64 tokens. Values retain their JSON scalar spelling, including
quotes and escapes, up to 127 bytes. The parser accepts booleans, finite numbers
and quoted strings. A notification can carry up to 21 property triples and a
queued GET or SET up to eight properties, subject to the line limit.

[Cooperative Auto v1](COOPERATIVE_AUTO.md) reserves service 91 properties
50 through 59. Private traffic shares the poll cadence and active request
slot, bypasses the public queue and cache and resolves ambiguous writes
through a direct status read.

## Polling and completion

The MCU asks for work with `get_down`. The ESP32 keeps eight queued requests and
one active request. Only adjacent single-property writes to the same property
without a completion observer can coalesce. A poll during an active request or
while the transport is desynchronized returns `error`. Otherwise the ESP32 sends
the first applicable reply in this order.

1. Dispatch the head of the queue if eligible, at least 500 ms after the preceding
   request. Immediate UART acknowledgements have no such delay.
2. Send a pending `down MIIO_net_change` notification.
3. On purifiers, request `down MIIO_mcu_version_req` once if the version is missing.
4. Send `down none`.

| Request after `down` | Fields after `result` |
| --- | --- |
| `get_properties SIID PIID ...` | `SIID PIID status` for every property, followed by its value only for status zero |
| `set_properties SIID PIID value ...` | `SIID PIID status` for every property |
| `action SIID AIID` | `SIID AIID status`, with optional `PIID value` pairs on success |

An accepted result receives `ok`. A nonzero status rejects that item. Successful
GET items in the same response can still update the cache. Incomplete,
duplicate, extra or mismatched result fields cause `error` and leave the request
pending until a valid reply or the deadline.

### Timeouts and link recovery

Each request has 4,000 ms from enqueue, including queue time. The transport
checks deadlines even when the MCU stops polling.

| Condition | Effect |
| --- | --- |
| Unsent request expires | The caller receives an expiry. Nothing went on the wire. |
| Active GET expires | Abandon the read, cancel queued work and require a fresh core read before writes. |
| Active SET expires | Report an unknown outcome and attempt a GET behind existing work. The robot excludes write-only IDs. |
| Active ACTION expires | Report an unknown outcome without replay or automatic readback. |
| RX data loss | Drop queued work and invalidate cached data. A transmitted request can still complete or expire. Require a core read before writes. |
| A request cannot be transmitted, or the peer replies with a bare `error` during a request | Cancel queued work and stop dispatch. Telemetry can still arrive. |

Expired writes and actions are never retried automatically. Their IDs are held
for 2 s. A matching request waits at the head of the queue within its own
deadline. A late result without a matching active request receives `error`.
There is no transaction ID on the wire, so a sufficiently late result can
match a newer request for the same IDs.

For a purifier, the core read must return both power and mode. On MJSTG1,
a successful read of status `2:1` is sufficient. The [robot link](../robot/main/robot_link.c)
defines this recovery condition.

The purifier's in-flight guard and persistent ambiguity flag protect against
an ESP32-only restart after a transport fault. Clearing a latched fault requires
confirmation that the MCU reset, followed by a fresh read of power and mode.
See [lifecycle and recovery](LIFECYCLE_RECOVERY.md).

## Inbound data and mb3 mapping

The cache holds 64 properties on a purifier and 24 on the robot. A GET or
`properties_changed` sample that parses but fails the model's type or range
check is discarded individually. The GET item receives `MIOT_VALUE_REFUSED`
(`-4005`). The remaining samples commit together. Malformed batches, duplicate
retained keys or insufficient cache space leave the cache unchanged.

A successful SET can refresh an existing cached setpoint without emitting a
report. On 3H, `10:8` and `10:9` are excluded from this shortcut. Use a fresh GET
or report to check the actual motor state. Readings expire after 180 s for the
Matter mapping. Faults can invalidate individual measurements sooner.

The 3H adapter attempts a GET every 5 s. Each accepted request advances the
sequence **core, core, extra**. Contention or maintenance can extend the interval.

| Batch | 3H properties |
| --- | --- |
| Core | Power `2:2`, mode `2:5`, Favorite index `10:10`, PM2.5 `3:6`, humidity `3:7`, temperature `3:8`, fault `2:1`, preset `2:4` |
| Extra | Filter life `4:3`, filter hours `4:5`, child lock `7:1`, brightness `6:1`, RPM `10:8`, buzzer `5:1`, alternating reboot cause `15:6` and target RPM `10:9`, door `15:5` |

On 3H a Matter speed of zero switches power off. Speed 1–15 requests power on,
Favorite mode (`2:5=2`) and zero-based index `10:10` in a single SET. The
3H may also report an index of 15 for a motor target outside those 15 steps.
That value is visible to miIO, and the Matter Favorite setting is unavailable.
The 3H compatibility heartbeat requests `13:9=60` every 60 s when enabled
and when the link is available. The [3H schema](EXTERNAL_UART_RESEARCH.md)
identifies it as an AQI heartbeat.

The 3H accepts PM2.5 through `3:6` up to 600 µg/m³ on the ordinary link.
With an armed project MCU, Matter can report up to 1,000 µg/m³ while
the [miIO getter](../main/miot_map_3h.c) caps the result at 600 µg/m³.

The [property dispatcher](../main/miot_map_3h.c) blocks private service 91
properties 50–59 on all five purifiers before model-specific handling.
For [miIO LAN](MIIO_LAN.md), the 3H passes other unlisted property IDs to the
controller. The four additional purifier profiles validate ordinary requests
against their own property maps. This difference is independent of which
properties have a Matter mapping.

Elite, 4, 4 Pro and Smartmi cycle through **core, core, extra, core, core,
product** with [profile-specific IDs](../main/purifier_wire.h). The product
batch requests filter life and hours at `4:1` and `4:3` on Elite, 4 and 4 Pro,
and `4:3` and `4:5` on Smartmi. The 4 and 4 Pro also request filter days at
`4:4`. A request does not guarantee that the installed controller supplies a value.

The original Elite, 4 and 4 Pro controllers send `set_mcu_auto_ota on` at
startup and wait for `ok`. This acknowledgement does not initiate a transfer.
The 4 and 4 Pro have 12 Favorite levels. Their fault `2:2` is 1 for
the particle sensor, 2 for temperature, 3 for humidity and 4 for a missing filter tag.
Elite and Smartmi have 15. Smartmi omits Manual mode (Preset in Matter). The robot uses its own
[read and action schedule](../robot/docs/MIOT_RPC.md).

`event_occured` uses a separate namespace. On 3H the Cloud receiver can forward
events when enabled. The UART acknowledgement is independent of upload.
A supported [service 91 panel request](MIIO_EXTENSIONS.md) can ask the ESP32 to
open commissioning. Neither path creates a generic Matter event stream.

## Handshake, time and network state

`model` accepts the identity compiled into the image. `mcu_version` carries
four decimal digits. The purifier's version request repopulates this field
after an ESP32-only restart. `version` returns the ESP application descriptor.
`ble_config set/dump` uses separate legacy metadata with the spelling
`0.1.0_XXXX`. Elite also accepts `echo off`. Other queries include `arch`,
`mac`, `net`, `time` and `time posix`.

Calendar replies use UTC, Unix time uses seconds and the reply is `0` until
Matter or SNTP supplies valid time. [Local schedules](TIME_SYNC.md) use the
Matter Time Synchronization cluster's timezone and DST settings separately.

On purifiers the display state is `unprov` without saved Wi-Fi, `offline`
when configured but disconnected, `local` when connected without a fabric and
`cloud` when connected with a fabric. Here `cloud` is a display state. It says
nothing about Xiaomi account login. A maintenance operation can override the
state with `updating` and a [progress value](UPDATE_PROGRESS.md) from 0 to 100.
After release the ESP32 reports the current connectivity state again.

## Lifecycle and remaining boundaries

On the stock 3H MCU both two-button gestures (5 s and 15 s) send `restore`.
This **factory resets the ESP32**, removing fabrics, Wi-Fi and the owner's
Xiaomi binding while preserving device identity. A bare `reboot` restarts
the ESP32. For either operation the ESP32 checks admission, sends `ok` and
schedules execution 4 s later. A failed acknowledgement cancels admission.
The acknowledgement alone cannot establish that the reset completed.

The stock manufacturing command `factory`, unsolicited `update_me` and legacy
`props` and `event` commands are unsupported. The development image has a
[controller updater](MCU_UPDATE.md) for all five purifiers. The ESP32
offers firmware with `down update_fw`. Transfer, confirmation and recovery
depend on the model. The [automatic update policy](MCU_UPDATE.md#by-itself)
can replace the original application without saving a backup.
MJSTG1 retains its original controller firmware.

## Thread ownership

The UART task feeds the parser and ticks deadlines under the wrapper mutex.
Application tasks enqueue work or copy cached values through the same wrapper.
Callbacks run synchronously. Copy any values needed later and avoid re-entering
the transport from a callback. See [validation](VALIDATION.md) for the host and
emulator checks.
