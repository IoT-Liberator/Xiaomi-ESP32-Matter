# Stock ESP32–STM32 UART contract: first verified reconstruction

Status: historical static firmware evidence, reconstructed 2026-09-09. The phase sections
record knowledge at that date. The current repository uses the reconstructed bounded ASCII
transport; its firmware builds and host tests are recorded in [VALIDATION.md](VALIDATION.md).
The earlier binary `55 AA` prototype was superseded. Hardware capture, flash and physical
compatibility qualification remain outstanding. The stock grammar and model-specific
assumptions below remain separate from application policy.

## External corroboration (2026-09-09)

[External R&D](EXTERNAL_UART_RESEARCH.md) cross-checks the stock reconstruction with
both ESPHome implementations, model-schema versions and reported mb3 operation.
It adds an evidence-backed 13:9=60/60-second compatibility heartbeat, published fault
and event IDs, typed properties and startup/configuration candidates. The earlier
phase sections preserve what was and was not established from the dump alone;
use the [current gap matrix](STOCK_UART_GAPS.md) for outstanding work.

## Evidence and provenance

The analysis used a 4,194,304-byte device backup. The original image stays private.

The model string `zhimi.airpurifier.mb3` appears in the device configuration area.
The application contains the build date/time strings `Nov 22 2019` / `19:15:42`;
these are build strings, not an acquisition date. Phase 3 also identifies the
UART `version` getter as returning `2.0.8` (not a verified vendor release history).

Local evidence is in `../Exports/firmware-analysis/` relative to the repository:

- `manifest.json`: partition/image/segment inventory and integrity checks.
- `stock-uart-evidence.txt`: command registry, targeted decompilation, segment hashes.
- `stock-uart-literals.json`: literal values resolved directly from the dump.
- `scripts/inspect_dump.py`: read-only image inventory, ESP checksum and appended SHA checks.
- `scripts/DecodeUart.java`: repeatable Ghidra command-handler extraction.

Ghidra was run on a copied project with `-readOnly -noanalysis`. Temporary function
creation was discarded. All seven mapped app0 segment hashes match the corresponding
dump bytes. The original Ghidra project was not edited. Existing analysis reports
5,942 functions; this is not a measure of correctness or completeness.

**Existing function names are hypotheses.** For example, `CmdWifiSetStaticIp` at
`0x400de980` is registered as `cmd.mcu_version`, and `JsonParseBool` at `0x400e7058`
is the serial line reader. Registry pointers and code behavior take precedence.
Some decompiled signatures omit arguments; do not translate pseudocode mechanically.

## Flash layout

| Partition | Offset | Size | Observation |
|---|---:|---:|---|
| nvs | 0x009000 | 0x004000 | Device state; not exported |
| otadata | 0x00d000 | 0x002000 | OTA selection state |
| phy_init | 0x00f000 | 0x001000 | PHY data |
| miio_fw1 | 0x010000 | 0x160000 | OTA slot 0 |
| miio_fw2 | 0x170000 | 0x160000 | OTA slot 1; byte-identical to slot 0 |
| test | 0x2d0000 | 0x013000 | Separate two-segment executable |
| mimcu | 0x2e3000 | 0x100000 | Entirely 0xff; no STM32 firmware here |
| coredump | 0x3e3000 | 0x010000 | Reserved crash storage |
| minvs | 0x3f8000 | 0x004000 | Manufacturing/device configuration; not exported |

Bootloader, both OTA applications and the test image pass the ESP image checksum.
Bootloader and both OTA applications also pass their appended SHA-256 checks.
These checks establish byte integrity, not authenticity or secure-boot status.
The dump does not establish the device's eFuse/security configuration.

A Matter image has not been shown to fit the stock 0x160000-byte slot. Preserving
STM32 behavior and supporting an app-only update into the stock layout are distinct
requirements. Do not overwrite manufacturing/configuration partitions by assuming
that a generic Matter flash layout is interchangeable.

## Physical transport and line framing

The application setup at `0x400e2ad4` calls `McmdCreate` (`0x400df058`) with serial
port argument 1. Its I/O constructor (`0x400e6fe8`) calls `0x400f571c`:

- UART1, baud literal `0x1c200` = 115200.
- TX GPIO17, RX GPIO16, from `uart_set_pin(1, 0x11, 0x10, ...)`.
- UART configuration values: data bits 3, parity 0, stop bits 1, flow control 0
  (ESP-IDF enum encoding for 8N1 without hardware flow control).
- RX and TX driver buffers: 0x400 bytes each.
- `0x401537c8` is corroborated as `uart_set_pin` by its own diagnostic strings;
  `0x40153aa4` similarly identifies `uart_param_config`.

Normal outgoing lines are ASCII plus one CR (`0x0d`), appended by `0x400e71e0`.
Echo/debug mode takes a separate terminator path and is initially disabled.
There is no `55 AA`, binary SIID header, or additive frame checksum in this path.

Reader `0x400e7058`:

- CR ends a line. LF alone is ignored, not a line delimiter.
- Accepts printable ASCII 0x20–0x7e; skips leading spaces and other control bytes.
- BS (0x08) and DEL (0x7f) remove the preceding buffered character.
- Uses 50 ms read slices. The command task supplies a 1000 ms inactivity budget.
- Its 900-byte command buffer holds at most 899 characters plus NUL; on overflow
  the current call returns an empty line. A replacement should explicitly discard
  oversized input through CR rather than accidentally execute a trailing fragment.

Argument tokenizer `0x400df278` uses spaces by default and tracks double quotes and
backslash escapes. Values containing spaces must not be split by naive whitespace
parsing. Handlers use up to 64 argument pointers. Preserve value representation until
its MIoT type is known; booleans, numbers and quoted strings are not interchangeable.

## Command registry and direction

Registry entries start at RAM `0x3ffc33a8` (16 bytes per entry); app image file offset
`0x3cbf0`. The `cmd.` prefix is internal dispatch metadata, not transmitted on UART.

| STM32 → ESP32 command | Handler | Established behavior |
|---|---|---|
| model | 0x400de8a8 | Validates a dotted model string, then replies `ok` or `error`; also has a query path |
| mcu_version | 0x400de980 | Requires a four-character digit-form version, stores it, replies `ok`/`error` |
| ble_config | 0x400e2d8c | `dump` query and `set <product_id> [version]`; see the phase 2 findings below |
| get_down | 0x400deef8 | Delivers pending work, then changed network status/BLE notifications, otherwise `down none` |
| properties_changed | 0x400ddc08 | Parses one or more SIID/PIID/value triples, updates property storage, replies `ok`/`error` |
| result | 0x400def78 | Completes an outstanding transaction through 0x400dcba0 |
| error | 0x400defb0 | Routes a transaction failure through 0x400dcc30 |
| net | 0x400deca0 | Returns current network state as an ASCII token |
| time | 0x400ded5c | Epoch or calendar time query; see phase 2 below |
| version | 0x400dec88 | Version query |
| reboot / restore | 0x400dea0c / 0x400dea28 | Device lifecycle hooks; Matter behavior requires explicit design |

Other registered commands include `json_get_down`, `json_ack`, `json_send`, `props`,
`event`, `event_occured`, `echo`, `help`, `mac`, `arch`, `getwifi`, `setwifi`,
`config_router`, `factory`, `update_me`, `call`, `store`, and `log`. Their presence
in the ESP implementation does not prove which are used by this STM32 revision.

## Polling and transactions

The STM32 polls for work. `get_down` first calls `0x400dc8ac`, which manages a single
outstanding transaction state, response/error callbacks and a timeout budget.
Do not implement unsolicited binary writes as a substitute for this transaction.

The stock RPC serializer at `0x400dd47c` handles `set_properties`. It creates:

`down set_properties <siid> <piid> <value> [<siid> <piid> <value> ...]\r`

Evidence: `0x400dcdb8` appends SIID and PIID using `%u ` and appends the original value;
`0x400df3a8` prefixes `%s `; `0x400df450` trims trailing spaces. The value's original
JSON string quotes are retained by the input serializer.

The corresponding completion callback at `0x400dd734` parses triples of
SIID/PIID/status from `result` arguments. Status is distinct from the property value.
`0x400dcba0` invokes the active callback, sends `ok` on successful processing or
`error` on failure, then clears the outstanding state. An unsolicited `result`
without an active transaction follows the error path. A successful command status
must not be conflated with measured telemetry or confirmed motor behavior.

`get_properties` and `action` have separate serializers at `0x400dd098` and
`0x400dcdf0`. Their distinct completion formats are reconstructed in phase 2 below.

When idle, `get_down` may return `down MIIO_net_change <state>` before `down none`.
Network state changes are tracked by `0x400ded0c`. The Matter adapter must decide
how local commissioning/connectivity maps to this legacy UI contract; the original
Xiaomi `cloud` state must not be assumed to mean Matter fabric membership.

### Reconstructed examples, not captured hardware traffic

```text
STM32 -> ESP32: properties_changed 3 6 12 3 7 45\r
ESP32 -> STM32: ok\r

STM32 -> ESP32: get_down\r
ESP32 -> STM32: down none\r

STM32 -> ESP32: get_down\r
ESP32 -> STM32: down set_properties 2 2 true\r
STM32 -> ESP32: result 2 2 0\r
ESP32 -> STM32: ok\r
```

The last example illustrates serializer/completion grammar only. The 2/2 power
mapping is inherited from the repository and is not independently established by
this generic ESP firmware. Actual types and accepted values require STM32 evidence.

## Required implementation changes and remaining evidence

1. Replace the binary transport with bounded CR-line framing and a quote-aware
   tokenizer, tested with fragmented reads, batched lines, invalid input and overflow.
2. Add a UART1 driver on the recovered pins, isolated from console logging.
3. Add a polling-driven queue with one outstanding transaction, matched result/error
   handling, expiry and explicit failure reporting. The recovered default RPC budget
   is 4000 ms, including queue time (see below); qualify it against captures.
4. Implement boot identity/version/configuration responses, property reports and
   network/time queries used by the actual STM32. Record an observed boot transcript
   before claiming a mandatory handshake order.
5. Validate the purifier-specific MIoT map, value types, watchdog, restart recovery,
   UI buttons, filter/door faults and offline behavior with bidirectional captures.
6. Integrate actual Matter endpoints, reporting, commissioning and persistence;
   current endpoint functions only maintain local state and logs. Compile and measure
   the image before deciding the flash/OTA layout.

**Unverified legacy claims:** register 13:9, the watchdog refresh interval, the
waiting/ready interpretation and the complete purifier SIID/PIID map are not proven
by this pass. The stock ESP is a generic MIoT coprocessor; its dynamic serializer does
not contain a complete purifier-specific register contract. The `mimcu` partition
cannot fill this gap because it is erased.

Next evidence should be two separately identified RX/TX streams: cold boot, idle,
local power/mode/level changes, property updates and reconnect behavior. Captures
must retain timing to distinguish polling cadence, acknowledgements and watchdogs.
No live device operation is part of this static investigation. Hardware qualification
remains necessary before describing a generated Matter image as a drop-in replacement.

## Phase 2: results, deadlines, boot queries (2026-09-09)

Canonical evidence: `stock-uart-phase2-evidence.txt` contains targeted decompilation
and instruction listings; `stock-uart-phase2-literals.json` resolves literal-pool
references against verified application bytes. `scripts/InspectTargets.java` and
`scripts/resolve_literals.py` reproduce these artifacts. Intermediate exploratory
exports are not authoritative; only the explicitly cited canonical exports support
this document. The seven mapped segment hashes were rechecked in this pass.

### Property reads, writes and actions have different result grammars

| Operation | ESP32 → STM32 after polling | STM32 → ESP32 |
|---|---|---|
| Read | `down get_properties S P [S P ...]` | `result S P CODE [VALUE if CODE=0] ...` |
| Write | `down set_properties S P VALUE [S P VALUE ...]` | `result S P CODE [S P CODE ...]` |
| Action | `down action S A [P VALUE ...]` | `result S A CODE [P VALUE ...]` |

Every line has a trailing CR. `S` is SIID, `P` is PIID, `A` is AIID. The tokens
represent decimal IDs; status codes are signed decimal. Values retain their lexical
representation, including quotes around strings. Numeric parsing at `0x400e565c`
and signed parsing at `0x400e5a60` confirm that misleading Ghidra names containing
“Mac” or “U32” do not describe these functions correctly.

The read callback (`0x400dd2e4`) consumes four arguments for success, three for
failure. A mixed response can therefore be:

```text
result 3 6 0 12 3 7 -4001\r
```

This is a constructed grammar example, not a capture or evidence of the meaning of
these particular IDs/error code. The write callback (`0x400dd734`) always consumes
triples. The action callback (`0x400dd904`) requires at least three arguments and
an odd total count; it checks the returned SIID/AIID against the outstanding action.
Output property/value pairs are used only for a successful action.

Pending property records are initialized to status **-4004** (`0x400dcd80`, literal
at `0x400d0ce0`) before response matching. The JSON result serializer (`0x400dcd04`)
includes each record's status. Consequently, a UART `ok` acknowledges successful
processing of the result, not necessarily success of every requested property.
Do not use that acknowledgement alone to update Matter reported attributes.

The stock numeric/token parsers are permissive and some incomplete-input branches
have weak bounds checks. A new implementation should reject incomplete groups,
invalid numbers, unmatched identities and unterminated quotes explicitly. Wire
compatibility does not require reproducing unsafe malformed-input behavior.

### Deadline provenance and transaction identity

The default session initializer (`0x400d9b3c`, called by `0x400eeb24`) writes
`0x0fa0`, **4000 ms**, from literal `0x400d06bc`. `0x400ef240` allows callers to
supply an override, but the inspected UDP and stream receive paths (`0x400eaab4`,
`0x400ed50c`) pass zero and retain the default.

`0x400ef84c` fetches a queued request and sets its available UART budget to:

`session deadline budget - elapsed time already spent in the session`

`0x400d56dc` computes elapsed milliseconds from a saved timestamp using the 10 ms
RTOS tick; its existing name `OsTicksToMs` is incomplete. The UART timeout is not
an unconditional four seconds starting after `down` is sent.

Relevant command-context fields recovered from `0x400dc8ac` and `0x400dcba0`:

| Byte offset | Meaning |
|---|---|
| 0x30 | Active transaction state: 0 idle, 1 ordinary RPC, 2 MCU-update path |
| 0x34 | Saved transaction timing origin in milliseconds |
| 0x38 | Remaining budget transferred from the parent RPC |
| 0x3c | Parent RPC ID, retained internally |
| 0x60 | Result callback |
| 0x64 | Error/expiry callback |

The ordinary property/action wire messages do **not** carry that parent RPC ID.
The active handler and property/action IDs provide correlation. A replacement
must keep one outstanding operation and handle late replies conservatively: a late
reply for the same IDs cannot be distinguished from a newer request solely by the
wire fields. Automatically dequeuing another same-ID operation after timeout can
misattribute the old reply. A drain/recovery policy needs timing evidence.

While an ordinary RPC is outstanding, another `get_down` follows the `error`
response path rather than resending the command. An expired transaction invokes
its failure callback and is cleared. `result` with no active request also returns
`error`. These are different cases from idle `down none`.

The explicit `error` handler (`0x400dcc30`) tokenizes on spaces and commas while
respecting quotes; it accepts a quoted message and an optional numeric code, e.g.
`error "example failure",-4001`. Missing message/code use internal fallbacks.
Its UART acknowledgement depends on the active failure callback; do not assume
it always returns `ok`. Timeout diagnostics use **-9999 / `user ack timeout`**.

### BLE configuration is product metadata

Correct command forms, from `0x400e2d8c` and literal-pool values:

- `ble_config dump` calls `0x400e4cbc` to format product/version information.
- `ble_config set <product_id> [<version>]` accepts a product ID up to 65535;
  the optional version is exactly four decimal digits, at most 9999.
- The dump formatter uses literal pieces `[` / `"product id":%d,` /
  `"version":%s_%04u` / `]`. Do not assume its output is valid JSON.

The earlier `get` label was incorrect and has been corrected. The old protocol
notes' `<cap_bitmap>` label is also unsupported: the recovered code uses product
metadata. The actual product ID supplied by this STM32 must come from a capture
or separately verified configuration; the generic ESP application does not
establish a fixed boot value for it.

### Time queries return epoch/calendar time, not just uptime

`time posix` returns decimal epoch seconds via `0x400ded5c` and `%u` formatting.
The time source (`0x400d5728`) is uptime plus a stored epoch offset. The NTP callback
at `0x400df888` updates that offset through `0x400d573c`; the offset is not a fixed
compile-time epoch. Before synchronization, the value may not represent real time.

`time` without arguments uses the configured timezone offset. `time <hours>`
converts the argument to seconds by multiplying by 3600. The handler accepts offsets
within ±43200 seconds and replaces out-of-range offsets with zero. Calendar output
uses `%d-%02d-%02d %d:%02d:%02d`; the hour is not zero-padded. These are queries,
not UART commands for setting the wall clock.

Matter commissioning, Wi-Fi readiness, and valid SNTP time must remain separate
states. A substitute must provide compatible time replies without making up a
successful synchronization state.

### Network notifications and the unresolved STM32 watchdog

`net` and `down MIIO_net_change <state>` use these exact tokens:

| Internal state | Token |
|---:|---|
| 0 | `unprov` |
| 1 | `uap` |
| 2 | `offline` |
| 3 | `local` |
| 4 | `cloud` |
| 5 | `updating` |

`0x400ded0c` emits a notification only when the state differs from the saved value.
The setter updates that saved value before transmission; delivery/retry behavior
should be checked in captures. An ordinary queued transaction takes priority over
these notifications in `get_down`.

The command task (`0x400df214`) services property/event flushing and reads commands.
The reconstructed RPC deadline is **not evidence of a purifier watchdog**. No
13:9 refresh schedule, required boot command order, or STM32 motor/fault semantics
has been established by this pass. The generic property RPC mechanism permits a
remote client to access arbitrary SIID/PIID pairs, so it cannot by itself prove
which properties the purifier requires autonomously.

Phase 3 below follows the reset commands and property-cache retry behavior.
Remaining evidence gaps are tracked in [STOCK_UART_GAPS.md](STOCK_UART_GAPS.md).

## Phase 3: offline operation, identity and lifecycle (2026-09-09)

Canonical extraction: `stock-uart-phase3-evidence.txt` (29 functions with instruction
listings) and `stock-uart-phase3-literals.json`. Segment hashes still match the dump.
The `ProjectNotes.java` read-only inventory covered all four Ghidra programs. All
four are Xtensa ESP32 imports; `img2` maps the two segments of the `test` executable.
There are no listing comments in the five standard comment categories. This rules
out a separate STM32 import or explanatory listing comments in this project; it
does not rule out evidence elsewhere outside this directory.

### Telemetry acknowledgement is independent of Xiaomi cloud delivery

The `properties_changed` handler at `0x400ddc08` parses triples and calls the local
cache writer `0x400ddb24`. It sends `ok` when those writes succeed. There is **no
cloud-connectivity test or cloud-ack wait before this UART acknowledgement**.

The cache key is `(device identity, SIID, PIID)`; each record keeps the latest value
and marks it dirty. Repeated reports for one property overwrite that value rather
than appending an unbounded history. Values are copied out of the RX buffer.
A failure in a later triple can occur after earlier triples were already applied;
the original multi-property input path is not atomic.

Cloud forwarding is separate:

- `0x400de71c` attempts property/event flushing approximately once per second.
- `0x400de41c` requires a dirty record, no in-flight upload, more than 1000 ms
  since the record's last acknowledgement timestamp, and the connection predicate.
- Sending marks a record in-flight, stores the upload message ID, and clears dirty.
- A newer UART report marks it dirty again even while that upload is outstanding.
- The cloud callback `0x400dde80` updates records through `0x400dddd0`: it clears
  in-flight; failure marks dirty; success does not erase a newer dirty update.

A Matter implementation can therefore accept/cache valid STM32 telemetry and send
`ok` while Wi-Fi is disconnected or no Matter fabric is commissioned. Publish from
that cache when Matter is ready. This conclusion concerns the UART receiver's
acknowledgement contract, not the unresolved meaning of network UI states or the
purifier's watchdog. Do not fabricate Xiaomi cloud connectivity to make telemetry
acknowledgements work; this path does not require it.

### Events are a distinct inbound channel

`event_occured` is spelled that way in the firmware registry. Handler `0x400de2e8`
accepts an even argument count of at least two:

`event_occured <SIID> <EIId> [<PIID> <VALUE> ...]\r`

It copies/queues the event and attempts flushing, then sends `ok` on successful
local enqueue; it does not wait for an asynchronous cloud acknowledgement. An
adapter must preserve events separately from the latest-property cache: occurrences
may matter even when the associated property's value did not change. The meanings
of actual event IDs, including any door/filter/fault events, are still unknown.

Legacy `props` (`0x400dee14`) accepts name/value pairs and `event` (`0x400deea0`)
accepts an event name plus arguments. These use space/comma delimiters (literal
`" ,"`), unlike the numeric MIoT handler's default space-only delimiter. A single
unconditional “split on comma” tokenizer would corrupt quoted CSV property values.
Support for these legacy channels depends on which commands appear in real boot
and operation traces; their presence alone does not prove this STM32 uses them.

### Exact identity and echo replies

| Query | Recovered response/behavior | Evidence |
|---|---|---|
| `arch` | `esp32\r` | 0x400dec70 → 0x400e5f78; literal 0x400d1824 |
| `version` | `2.0.8\r` in this image | 0x400dec88 → 0x400da424; literal 0x400d09b0 |
| `mac` | 12 lowercase hexadecimal digits, no colons, then CR | 0x400de870; `%02x` repeated six times at literal 0x400d0e08 |
| `model` | Current model string; setter persists `psm_model` only if changed | 0x400de8a8 → 0x400e29b8 and 0x400d745c |
| `echo on` / `echo off` | Toggles line-I/O echo/debug mode, then acknowledges | 0x400de82c → I/O callback 0x400e7244 |

The echo flag changes character echo and response terminators, so it is not just
an ignored diagnostic option. It starts disabled. A Matter firmware should identify
its own software version; whether the STM32 imposes any version compatibility test
is not established by the getter in the ESP firmware.

### Reboot, restore, factory and MCU update must not be conflated

**`reboot`:** `0x400dea0c` sends `ok`, then calls the reboot dispatcher at `0x400da048`.
That dispatcher schedules reboot hooks with a **4000 ms delay**, or invokes the
shutdown path directly if scheduling fails. This is another use of the same numeric
constant, separate from the RPC deadline. Do not interpret it as a UART watchdog
interval. The terminal low-level reset wrapper has unreliable existing Ghidra
boundaries; the confirmed evidence here is the acknowledgement, scheduling and hooks.

**`restore`:** `0x400dea28` always acknowledges `ok`, but may deliberately do nothing.
When local restore is disabled, restoration is suppressed if the connection predicate
is true **or uptime is at most 3599 seconds**. Otherwise it invokes restore hooks
followed by the reboot dispatcher. Thus `ok` alone does not prove a reset occurred.
The transport-facing firmware must distinguish a soft reboot from resetting Wi-Fi
credentials or deleting Matter fabrics. The mapping of the purifier's physical
button sequence to these commands still needs capture evidence.

**`factory`:** `0x400dea9c` acknowledges and enters `0x400e15fc`: restore hooks run,
factory-network credentials are selected, and a network restart is scheduled after
1000 ms. It is a manufacturing-network workflow, not a synonym for ordinary reboot.
The replacement must not blindly recreate a factory-network connection workflow.

**`update_me`:** `0x400dea74` calls `0x400e25dc`, which tries an MCU-update lock and
refreshes staged-image validity through `0x400e21c8`. Despite the existing names,
this is not “clear network configuration” or “erase MCU partition.” The instruction
listing preserves status in register a2, sets the ready flag only for a valid image,
and returns a nonzero status for a missing marker. The decompiler's `void` signature
for `0x400e21c8` loses that return value and must not be copied literally.

The staged-image marker is `0x584c4655`; the dump's entire `mimcu` partition is 0xff,
so it cannot satisfy that marker. The handler therefore cannot honestly promise an
MCU update from this dump. A Matter replacement should keep STM32 firmware updating
out of the normal control path and explicitly handle an unavailable update. The
XMODEM/update-transfer path has not been fully reconstructed or exercised.

### Consequences for the next implementation

- UART framing, local cache acceptance, event acceptance, and RPC completion need
  independent tests. Local `ok` must not depend on Matter readiness.
- Preserve unknown properties/events with their original lexical values for analysis;
  only established mappings should publish typed Matter attributes.
- Simulate each reset/update command distinctly before attaching lifecycle actions.
- Test a new property report arriving during an outstanding command/cloud-equivalent
  publication, duplicate reports, partial/malformed batches, and late RPC responses.
- The remaining key blocker is purifier-specific behavior, not the generic ASCII
  framing: boot order, mandatory services, watchdog, IDs/types/units and fault/UI
  behavior still require STM32-side evidence.
