# Implemented MIoT ASCII transport

Source evidence: [stock UART reconstruction](STOCK_UART_CONTRACT.md) and
[external R&D](EXTERNAL_UART_RESEARCH.md). This implementation is a bounded mb3
transport for the current Matter firmware. This document describes the 0.6.0 source contract;
stock reconstruction is historical evidence. Drop-in compatibility still requires hardware
qualification. The [LAN adapter](MIIO_LAN.md) and [experimental OTS client](XIAOMI_CLOUD.md)
use this same UART engine; Xiaomi BLE provisioning remains unfinished.

## Transport

UART1 uses TX GPIO17 / RX GPIO16, 115200-8N1, no flow control. Each line ends in CR.
The maximum wire line is 512 bytes including CR (511 text bytes). LF is ignored;
backspace/DEL remove the preceding buffered character. Leading spaces are skipped.
Non-ASCII/control bytes, oversized input or a 1000 ms partial-line timeout cause
input to be discarded through the next CR before parsing resumes.

Tokens retain JSON scalar spelling, quoted strings and escapes. Accepted scalar
kinds are booleans, finite numbers and quoted strings, up to 127 characters. Tokens
are capped at 64. Notifications may contain 21 property triples per line; queued
requests contain at most 8 properties. These are implementation limits, not claims
about every firmware revision. Arrays/objects/null are currently unsupported.

## Polling and completion

Commands enter an 8-entry queue. At most one request is active. Polling with
`get_down` delivers `down get_properties ...`, `down set_properties ...` or an
argument-free `down action SIID AIID`. Only adjacent, unobserved single-property writes to the
same property coalesce. Requests with a local completion observer keep their own transaction. Multi-property requests retain their order. Dispatch is
limited to one request every 500 ms; immediate UART replies are not rate-limited.

A queued request is stored in 532 bytes instead of the 1,072 of the request type: its values are
kept back to back, and a request is only accepted when it fits one wire line, which bounds them
(`MIOT_QUEUE_TEXT_MAX`). The queue still holds eight requests of any accepted size. Only writes
carry values: a value passed with a GET or ACTION request was never sent, is not kept, and is
reported back empty in the completion callback.

The 4000 ms budget starts when the request is enqueued. `tick()` expires queued
requests even without polling. A GET already transmitted that times out is abandoned:
it changed nothing on the MCU, so nothing is ambiguous. The unsent queue is cancelled and,
as after an RX loss, the core is read again before any write. The next snapshot
(at most 5 s) does that, and the link is whole within seconds
(`diagnostics.abandoned_reads` counts these). A late answer to the abandoned GET is checked
against the request then pending, like any other, and only an identical read can match it.
Before 2026-12-09, a timed-out GET latched the link like a write. An MCU that sent its own
request (`net`, `time`) in place of the answer, or a lost answer line, then left every
`get_down` answered `error` until the STM32 restarted.
A well-formed value the property map does not accept (outside its range, as a 10:8 of 36135
from the emulated MCU) is dropped alone and counted (`diagnostics.refused_values`): the rest of
its `properties_changed` line or GET result is taken and the line is answered `ok`. In a GET
result that element completes with `MIOT_VALUE_REFUSED` (-4005), which MIIO LAN returns for that
item. A malformed line (bad syntax, unknown ids in a result, duplicates) is still answered
`error` whole. Before 2026-12-09 one out-of-range value refused the whole line, so a periodic
group read was refused on every turn.

A SET or ACTION already transmitted that times out expires, as the stock module lets it
(owner's decision of 2026-12-09). The link is released at once: no latch, no restart, no
automatic retry, and the unsent queue keeps its order. Its outcome is unknown, and the caller
gets `MIOT_EXPIRED`:
- an expired SET has its properties read again (a GET of the same ids, queued behind what
  waits), so the cache and Matter show what the MCU really holds;
- an expired ACTION is reported as expired, and a MIIO LAN caller gets -4004 for it
  ([MIIO_LAN.md](MIIO_LAN.md)). Nothing is read for it.

The wire has no transaction IDs, so a late answer could be taken for a newer request with the
same ids. For `MIOT_QUARANTINE_MS` (2 s) after the expiry, no request touching an id of the
expired one goes on the line: it waits at the head of the queue, inside its own 4 s budget. A
late `result` meanwhile matches nothing on the line: it is answered `error`, completes nothing
and is counted (`diagnostics.late_results`). After the quarantine an answer later than 6 s
after the request could still match a new request of the same ids; that residual case is
accepted, as on the stock module. `diagnostics.expired_writes` counts the expiries. The RTC
in-flight guard is cleared by an expiry, as by an answer. Host tests:
`expired_action_late_result()`, `queue_regressions()` and `limits_and_failures()` in
`tests/miot_uart_parser_test.c`, and the expired SET in `tests/miot_map_3h_test.c`.

TX failure and an uncorrelated MCU `error` during an active operation still latch the link into
a passive/desynchronized state and cancel the unsent queue. The
transport continues accepting telemetry, but dispatches no further requests. The
application clears this latch only after an explicit operator assertion of an actual STM32
reset, then requires fresh core readback (power and mode) before accepting writes. ESP-only
restart is insufficient: an RTC in-flight guard and an NVS ambiguity latch preserve uncertainty.
There is no timed "drain" or automatic retry of ambiguous transactions. See
[LIFECYCLE_RECOVERY.md](LIFECYCLE_RECOVERY.md) for reset admission and persistence details.

RX data loss has a separate recovery path: discard unsent work and stale cache, then require a
successful core GET before resuming SET/ACTION. A request already on the line stays pending: its
answer may still arrive whole, and unanswered it expires like any other (a read is abandoned, a
SET or ACTION is quarantined and its ids read again). Lost bytes never latch the link. Before
0.8.1 a loss during an outstanding request latched it until an MCU reset was confirmed, and a
loss every few hours (seen on units with no download running) left a unit unreachable for the
MCU within a day.

- SET results contain complete, unique SIID/PIID/status triples matching the request.
- GET results contain SIID/PIID/status, plus a value only when status is zero.
- ACTION results contain matching SIID/AIID/status and optional property/value pairs.
- Incomplete, extra, duplicate or mismatched results return `error` without updating
  state or completing the active request. The deadline still applies.
- A valid result receives `ok`; nonzero property statuses complete as rejected.
  Successful GET values may still update the cache in a mixed-status response.
- SET success never fabricates telemetry. Confirmed state comes from reports or GET.

Completion callbacks distinguish done, rejected, expired, I/O-error and cancelled
requests. Callback pointers are synchronous and borrowed; callbacks must not reenter
the engine/public UART API or keep those pointers. Single-property coalescing replaces
an unsent intent; it does not create a second wire transaction.

## Inbound data and mb3 mapping

`properties_changed` is validated as a complete batch before committing to a 64-entry
cache. The cache records lexical values and timestamps, including unknown properties.
Invalid known mb3 types/ranges fail the whole batch. A full cache rejects new keys
without partially applying that batch. Snapshot getters distinguish unknown state
from valid false/zero. Matter snapshots expire values after 180 seconds; field-specific MCU faults can invalidate
measurements sooner. Communication loss does not refresh cached values.

`event_occured` has its own callback namespace, preserving each occurrence and its
arguments. The mb3 application adapter logs each event and hands it to one receiver, the
Cloud client when that is enabled, which uploads it ([XIAOMI_CLOUD.md](XIAOMI_CLOUD.md),
"Reports and events"); the receiver copies and returns, and the `ok` to the MCU does not wait
for it. The adapter does not expose Matter events or infer fault state from them. No event is
inserted into the property cache merely because its numeric ID matches a property.

Writable core controls: power 2:2, level 2:4, mode 2:5, beeper 5:1, brightness 6:1,
child-lock 7:1, Favorite index 10:10. The map Favorite helper batches
mode 2:5=2 and index 10:10=0..14; Matter speed 1..15 additionally includes power 2:2=true
in the same request. Matter speed zero means power off. Values outside declared ranges are rejected, not
clamped. The AQI update duration 13:9 is writable for 0..65534, so that a stock client's
status helper passes; the heartbeat below writes it as well. The conflicting 15:10 write, the
motor-favorite 10:7 path and the filter-reset action 4:1 are not enabled by the mb3 adapter
([DECISIONS.md](DECISIONS.md)). The generic engine supports argument-free actions; the
application admits two of them from the MIIO dispatcher, toggle 8:1 and toggle-mode 8:2
([MIIO_LAN.md](MIIO_LAN.md), "Actions"), and after either the power state has to be read again
before a toggle is computed from it.

The application attempts a GET every 5 seconds, beginning in its startup loop. Successful
queue admission advances a repeating core/core/extra sequence:

| Batch | Properties |
|---|---|
| Core (8) | Power 2:2, mode 2:5, Favorite index 10:10, PM2.5 3:6, RH 3:7, temperature 3:8, fault 2:1, preset level 2:4 |
| Extra (7) | Filter life 4:3, filter hours 4:5, child lock 7:1, brightness 6:1, RPM 10:8, buzzer 5:1, reboot cause 15:6 |

Thus each extra batch is requested nominally every 15 seconds; queue/admission failures can
extend that interval. The AQI heartbeat queues 13:9=60 every 60 seconds when enabled, subject
to queue budgets, recovery gates and lifecycle/OTA pauses. It is not a proven whole-MCU watchdog.

## Handshake, time and network state

Supported queries/reports: `model`, `mcu_version`, `ble_config set/dump`, `arch`,
`version`, `mac`, `net`, `time` and `time posix`. Only `zhimi.airpurifier.mb3` is
accepted as the model. Model/MCU/BLE metadata are kept in RAM; model persistence
and MCU version-triggered resynchronization are not implemented. The MCU announces its
version only when it starts, so after a restart of the ESP32 alone the first idle poll that
finds no version gets `down MIIO_mcu_version_req`, once; the MCU answers with `mcu_version`,
which then fills `mcu_fw_ver` in `miIO.info` and `_otc.info`. `version` returns the
actual ESP application descriptor version (`host-test` in host fixtures). The legacy
`ble_config dump` spelling `0.1.0_XXXX` is stored compatibility metadata, not the Matter
application version or evidence of an implemented Xiaomi BLE provisioning service.

The time callback replies `0` until either Matter or SNTP supplies valid time. `time posix`
returns Unix seconds; calendar replies use UTC. Numeric timezone requests are unsupported.
Matter local schedules use the separate Time Synchronization cluster's timezone/DST state;
UART calendar replies do not apply those offsets. IPv4 address loss preserves SNTP when
station IPv6 remains available; Wi-Fi disconnection clears both families and SNTP validity.
Matter time validity is tracked independently.

Network state starts `unprov`. Matter connectivity/fabric events update it to `unprov` without
saved Wi-Fi, `offline` when configured but disconnected, `local` when connected without a
fabric, or `cloud` when connected with a fabric. `cloud` is the STM32's legacy display token;
it does not indicate a Xiaomi cloud login. The adapter also accepts `uap`, which the current
connectivity mapping does not generate. An update of the ESP32 or the MCU shows `updating` for as
long as it holds the maintenance lease, as the stock module does (the stock MCU then draws its
"Updating" screen); the state the network reports meanwhile is kept and sent again when the lease
is released. A successful ESP32 update restarts with `updating` still shown, and the new image
sends its own state: the first MCU poll after a start gets the state, `unprov` included. Changes are delivered on
subsequent MCU polling. During an update and in the start after it, `updating` carries a step
0..100 (`down MIIO_net_change updating 37`, MIIO only): [UPDATE_PROGRESS.md](UPDATE_PROGRESS.md).

## Lifecycle and remaining boundaries

Bare `restore` is a factory reset of this firmware: the stock MCU sends it for both
two-button gestures (five and fifteen seconds), so with a stock MCU either gesture erases
fabrics, Wi-Fi and the owner's Xiaomi binding and keeps the unit's identity
([LIFECYCLE_RECOVERY.md](LIFECYCLE_RECOVERY.md)). It is admitted like `reboot`, replies `ok`, and
the reset runs on the Matter task 4000 ms later with RPC/heartbeat paused.
Bare `reboot` requires idle transport and no competing maintenance action, replies `ok`, then
restarts the ESP after 4000 ms with RPC/heartbeat paused. Failed ACK transmission cancels the
reservation; duplicate admission is suppressed for 30 seconds. An ACK confirms admission,
not successful execution of the later SDK operation.

`factory` (stock manufacturing setup), `update_me`, `echo`, legacy `props`/`event` and unknown
commands return `error`. Authenticated Matter factory reset is a separate administration
operation, described in [LIFECYCLE_RECOVERY.md](LIFECYCLE_RECOVERY.md). MCU updates and filter
reset remain unavailable. Physical panel gestures and every stock boot/UI interaction still
require qualification on the actual purifier.

## Thread ownership

The pure-C engine uses caller-owned fixed storage and requires serialized calls.
The ESP-IDF wrapper owns its singleton and mutex. A UART event task reads and feeds the parser under the same mutex used for peer-session
reset, handles FIFO/frame/parity/break errors and ticks deadlines. Data loss selects the
idle-readback or ambiguous-quarantine recovery path according to outstanding RPC state. The application task may enqueue requests or copy cached values
through the locking wrapper. Driver initialization, callbacks and startup are ordered
before the first RX task can run; time synchronization never delays UART startup.

Current testing/build evidence: [VALIDATION.md](VALIDATION.md). Earlier transport milestones:
[TRANSPORT_IMPLEMENTATION.md](TRANSPORT_IMPLEMENTATION.md).
