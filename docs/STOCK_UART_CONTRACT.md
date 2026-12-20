# Stock 3H UART contract

The stock ESP32 and STM32 in the Mi Air Purifier 3H exchange CR-terminated
ASCII commands. The STM32 initiates each poll. The ESP32 can answer a poll
with one pending request, a state notification or an idle response.

This reference describes the **original ESP32 firmware**. For the replacement
see [current UART behavior](MIOT_PROTOCOL.md), [3H compatibility limits](STOCK_UART_GAPS.md)
and [Matter features](MATTER_FEATURES.md).

## Evidence and provenance

The reference is a private 4 MiB image of `zhimi.airpurifier.mb3`. Its UART
`version` getter returns `2.0.8`. The embedded build strings read `Nov 22 2019`
and `19:15:42`. The seven mapped application segments match the source image.
Addresses below identify handlers in this build. The examples illustrate
the recovered grammar. Timing on a specific board requires observation of
both UART directions.

[Independent implementations and the published model schema](EXTERNAL_UART_RESEARCH.md)
provide a second source for wiring, message shapes and property meanings.
The ESP32 registry alone cannot establish which commands a given STM32 sends.

## Flash layout

| Partition | Offset | Size | Observation |
|---|---:|---:|---|
| nvs | 0x009000 | 0x004000 | Device state |
| otadata | 0x00d000 | 0x002000 | OTA selection state |
| phy_init | 0x00f000 | 0x001000 | PHY data |
| miio_fw1 | 0x010000 | 0x160000 | OTA slot 0 |
| miio_fw2 | 0x170000 | 0x160000 | OTA slot 1, identical to slot 0 in this image |
| test | 0x2d0000 | 0x013000 | Separate two-segment executable |
| mimcu | 0x2e3000 | 0x100000 | Erased in this image |
| coredump | 0x3e3000 | 0x010000 | Reserved crash storage |
| minvs | 0x3f8000 | 0x004000 | Manufacturing and device configuration |

Both application slots are `0x160000` bytes. The [current storage map](STORAGE_MAP.md)
describes the ESP32 build and its use of `mimcu` on 3H.

## Physical transport and line framing

The initialization path (`0x400e2ad4` → `0x400df058` → `0x400e6fe8` →
`0x400f571c`) selects UART1, 115200-8N1 with no hardware flow control,
TX GPIO17 and RX GPIO16. Each driver buffer is 1,024 bytes.

- The writer (`0x400e71e0`) appends one CR (`0x0d`) in normal mode. Echo is
  disabled by default.
- The reader (`0x400e7058`) ignores LF and skips leading spaces. BS and DEL
  remove the preceding buffered character. It uses 50 ms slices and a
  1,000 ms inactivity budget.
- The reader's 900-byte command buffer holds 899 characters plus NUL.
  The replacement uses [a 512-byte wire limit](MIOT_PROTOCOL.md#transport).
- The tokenizer (`0x400df278`) handles spaces, double quotes and backslash
  escapes. Handlers use up to 64 argument pointers.

## Command registry and direction

The 16-byte entries begin at RAM `0x3ffc33a8`, file offset `0x3cbf0`.
The `cmd.` prefix is internal to the dispatcher.

| STM32 → ESP32 command | Handler | Established behavior |
|---|---|---|
| model | 0x400de8a8 | Validates a dotted model string, then replies `ok` or `error`. Also supports a query. |
| mcu_version | 0x400de980 | Requires a four-character digit-form version, stores it, replies `ok`/`error` |
| ble_config | 0x400e2d8c | `dump` query and `set <product_id> [version]` |
| get_down | 0x400deef8 | Delivers pending work, then changed network status/BLE notifications, otherwise `down none` |
| properties_changed | 0x400ddc08 | Parses one or more SIID/PIID/value triples, updates property storage, replies `ok`/`error` |
| result | 0x400def78 | Completes an outstanding transaction through 0x400dcba0 |
| error | 0x400defb0 | Routes a transaction failure through 0x400dcc30 |
| net | 0x400deca0 | Returns current network state as an ASCII token |
| time | 0x400ded5c | Epoch or calendar time query |
| version | 0x400dec88 | Version query |
| reboot / restore | 0x400dea0c / 0x400dea28 | Separate lifecycle hooks |

Other registered commands include `json_get_down`, `json_ack`, `json_send`, `props`,
`event`, `event_occured`, `echo`, `help`, `mac`, `arch`, `getwifi`, `setwifi`,
`config_router`, `factory`, `update_me`, `call`, `store`, and `log`.

## Polling and transactions

`get_down` invokes `0x400dc8ac`. With a request in flight a second poll
returns `error`. When idle, the ESP32 checks queued work before pending
notifications and finally returns `down none`.

### Reconstructed examples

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

### Property reads, writes and actions have different result grammars

| Operation | ESP32 → STM32 after polling | STM32 → ESP32 |
|---|---|---|
| Read | `down get_properties S P [S P ...]` | `result S P CODE [VALUE if CODE=0] ...` |
| Write | `down set_properties S P VALUE [S P VALUE ...]` | `result S P CODE [S P CODE ...]` |
| Action | `down action S A [P VALUE ...]` | `result S A CODE [P VALUE ...]` |

Every line ends in CR. `S`, `P` and `A` denote decimal service, property and
action IDs. Status codes are signed decimal. A quoted string retains its
quotes. The GET, SET and ACTION serializers are `0x400dd098`, `0x400dd47c`
and `0x400dcdf0` respectively.

- GET (`0x400dd2e4`) consumes four tokens for success and three for failure.
  For example, `result 3 6 0 12 3 7 -4001` contains one value and one error.
- SET (`0x400dd734`) always consumes triples. A zero status indicates
  acceptance. Actual motor speed comes from telemetry.
- ACTION (`0x400dd904`) checks the service and action IDs. It uses optional
  property/value pairs only on success. The ESP32 replacement issues
  argument-free actions.

Pending property records start at `-4004` (`0x400dcd80`). The result
serializer (`0x400dcd04`) includes each record's status. An `ok` from
`0x400dcba0` acknowledges processing of the response even when individual
properties failed.

### Deadline provenance and transaction identity

`0x400d9b3c` sets the default session deadline to 4,000 ms. The UDP and
stream receive paths (`0x400eaab4` and `0x400ed50c`) keep this default.
`0x400ef84c` subtracts elapsed session time before passing work to UART.
The command context at `0x400dc8ac` and `0x400dcba0` contains these fields.

| Byte offset | Meaning |
|---|---|
| 0x30 | Active transaction state: 0 idle, 1 ordinary RPC, 2 MCU-update path |
| 0x34 | Saved transaction timing origin in milliseconds |
| 0x38 | Remaining budget transferred from the parent RPC |
| 0x3c | Parent RPC ID, retained internally |
| 0x60 | Result callback |
| 0x64 | Error/expiry callback |

The parent RPC ID stays on the ESP32. The wire exposes only the operation's
service and property or action IDs. Late replies to identical requests can
therefore be ambiguous. On expiry the stock firmware calls the failure
callback and clears the transaction. An unsolicited `result` returns `error`.
See [replacement timeout behavior](MIOT_PROTOCOL.md#timeouts-and-link-recovery).

### BLE configuration is product metadata

`ble_config set <product_id> [<version>]` takes a product ID up to 65535
and an optional four-digit version. The dump query (`0x400e2d8c` →
`0x400e4cbc`) formats the result using `[`, `"product id":%d,`,
`"version":%s_%04u` and `]`. This bracketed representation is specific to
the UART. The formatter alone does not establish a universal version prefix.

### Time queries

`time posix` returns decimal Unix seconds (`0x400ded5c`). The time source
adds an epoch offset to uptime and the NTP callback updates that offset.
The calendar form `time` uses the configured timezone offset. `time <hours>`
accepts an offset within ±12 hours and substitutes zero outside that range.
Calendar output uses `%d-%02d-%02d %d:%02d:%02d`. The [current clock
adapter](TIME_SYNC.md) uses UTC for UART calendar replies.

### Network notifications

`net` and `down MIIO_net_change <state>` use these tokens.

| Internal state | Token |
|---:|---|
| 0 | `unprov` |
| 1 | `uap` |
| 2 | `offline` |
| 3 | `local` |
| 4 | `cloud` |
| 5 | `updating` |

`0x400ded0c` tracks state changes. The replacement's [display policy](MIOT_PROTOCOL.md#handshake-time-and-network-state)
maps Wi-Fi and Matter state into these labels.

### Telemetry acknowledgement is independent of Xiaomi Cloud delivery

`properties_changed` (`0x400ddc08`) writes triples into the local cache
(`0x400ddb24`). It replies `ok` after successful local processing, including
when offline. A later invalid triple can follow earlier writes in this stock
implementation. The replacement validates the retained batch before commit.

The stock cache keeps the latest value by device identity, SIID and PIID.
`0x400de71c` attempts a flush about once per second. `0x400de41c` checks
connectivity and whether the record is dirty, already in flight or recently
acknowledged. The completion path (`0x400dde80` → `0x400dddd0`) marks failed
uploads dirty again and preserves newer pending values.

### Events are a distinct inbound channel

The registered spelling is `event_occured SIID EIID [PIID VALUE ...]`.
`0x400de2e8` acknowledges successful local enqueue. Each occurrence is
independent of the latest-property cache. Legacy `props` and `event` commands
use names and space/comma delimiters. Modern numeric MIoT commands preserve
commas inside quoted values.

### Exact identity and echo replies

| Query | Recovered response/behavior | Evidence |
|---|---|---|
| `arch` | `esp32\r` | 0x400dec70 → 0x400e5f78, literal 0x400d1824 |
| `version` | `2.0.8\r` in this image | 0x400dec88 → 0x400da424, literal 0x400d09b0 |
| `mac` | 12 lowercase hexadecimal digits without separators, then CR | 0x400de870, `%02x` repeated six times at literal 0x400d0e08 |
| `model` | Current model string. The setter persists `psm_model` only if changed | 0x400de8a8 → 0x400e29b8 and 0x400d745c |
| `echo on` / `echo off` | Toggles line-I/O echo/debug mode, then acknowledges | 0x400de82c → I/O callback 0x400e7244 |

### Lifecycle commands

| Command | Stock behavior |
| --- | --- |
| `reboot` | `0x400dea0c` acknowledges, then `0x400da048` schedules reboot hooks after 4,000 ms. Scheduling failure invokes shutdown directly. |
| `restore` | `0x400dea28` acknowledges before checking whether restoration is permitted. With local restore disabled, a connected session or uptime below one hour suppresses it. |
| `factory` | `0x400dea9c` invokes manufacturing network setup and schedules a network restart after 1,000 ms. |
| `update_me` | `0x400dea74` checks a staged MCU image through `0x400e25dc` and `0x400e21c8`. |

The replacement defines its own [reset behavior](LIFECYCLE_RECOVERY.md)
and initiates the [3H MCU transfer](MCU_UPDATE.md) separately.
