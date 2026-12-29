# MIIO extensions

**Service 91** connects the ESP32 to a compatible STM32/GD32 purifier controller
over the [ordinary ASCII transport](MIOT_PROTOCOL.md). Both sides use the same
`get_down`, `result`, `properties_changed` and `event_occured` grammar as the
stock 3H controller. The [MCU reference](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/v0.9.1/docs/MIIO_EXTENSIONS.md)
describes the 0.9.1 boards. The ESP32 discovers capabilities at runtime.

[Cooperative Auto v1](COOPERATIVE_AUTO.md) uses the [normative controller contract](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/47e4d0fe0350a8f796d50796faf13a46ae58bc3f/docs/EXTERNAL_AIR.md)
for 91:50–59. These addresses are private to the companion.

## 1. Principles

Service 91 on UART is independent of the [Matter clusters](MATTER_FEATURES.md)
and [miIO LAN methods](MIIO_LAN.md). A property listed here identifies an MCU
capability. It does not by itself create a control in a Matter app.

| Peer | Available over this link with the 0.9.1 project controllers or stock firmware |
| --- | --- |
| Stock 3H v17 | Ordinary MIIO only |
| Project 3H | Pairing display, timer, Identify, panel requests, fault and image data, sensor readings and curve state |
| Project Elite, 4, 4 Pro and Smartmi | Display, timer, Identify, fault and image data and sensor readings. The four MCU applications target simulation. Smartmi has no local commissioning gesture. |
| MJSTG1 | Uses the [Amicro protocol profile](../robot/docs/MIOT_RPC.md) without these purifier extensions |

## 2. Capability probe and arming

With `CONFIG_MCU_MIIO_EXT`, the ESP32 probes at startup and after accepting
a new `model` line. It requests `down get_properties 91 1`. The project MCU
answers `result 91 1 0 1`.
The [ESP32 adapter](../main/miot_ext.c) accepts a successful version of at
least 1. A cancelled probe can be queued again, as is one that expired before
the MCU polled for it: the bootloader is silent for several seconds while it
copies an update. A negative result, or no answer to a probe that was sent,
leaves ordinary MIIO active until the next identity sequence. A bare `error`
during a transaction follows the [transport fault rules](MIOT_PROTOCOL.md#timeouts-and-link-recovery).

The MCU arms its unsolicited reports and panel requests on a GET of `91:1`.
Direct reads and writes work before arming. After 3 s without a reply to
`get_down`, or on reset, the MCU disarms, clears the pairing display and
Identify state and starts a new identity sequence. The ESP32 can restore the
remaining display and Identify timers when the peer reconnects.

After arming, the ESP32 requests properties 2, 3, 4, 5, 6, 10, 11 and 13
together, then 12 and 14. The nominal refresh interval is 60 s. A missing reading affects
only that item.

## 3. Service 91 properties

R denotes a read, W a write and N a change report while armed. The 0.9.1 controllers share a base capability mask of 97 (1 + 32 + 64).
Firmware and sensor availability can change the mask.

| ID | Name | Access | Value |
| --- | --- | --- | --- |
| 91:1 | Extension version | R | `1` |
| 91:2 | Capabilities | R | 1 pairing display, 2 curve writes, 4 PM1.0 or PM10, 8 sensor fan, 16 sensor serial, 32 timer only, 64 Identify, 128 diagnostics, 256 Cooperative Auto |
| 91:3 | Fault mask | R N | Bits 0 stall backoff, 1 latched motor stop, 2 stale PM, 3 stale temperature or humidity, 5 settings EEPROM failure |
| 91:4 | Running image | R | Length and CRC-32 of the program, `"<length>,<crc32>"`, decimal length and eight lowercase hex digits |
| 91:5 | Firmware version | R | `"<major>.<minor>.<patch>+<build>"`, build in eight hex digits. Falls back to package version and build zero. |
| 91:6 | MCU unique ID | R | 24 lowercase hex digits |
| 91:7 | Last stop | R | `"<cause>,<step>,<stop>"`, how the run before this start ended. The [MCU reference](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/MIIO_EXTENSIONS.md#last-stop) explains the numbers. Read on request only. |
| 91:10 | PM1.0 | R N | µg/m³ on H42, provisional compatibility word on H44, `-4004` without a fresh reading |
| 91:11 | PM10 | R N | µg/m³ on H42, provisional compatibility word on H44, `-4004` without a fresh reading |
| 91:12 | Particle sensor fan | R | H42 sensor units, independent of the purifier motor RPM |
| 91:13 | Particle sensor serial | R | Quoted H43 identifier when available |
| 91:14 | Particle sensor kind | R | `"H42"`, `"H43"` or `"H44"`, `-4004` before the first valid frame |
| 91:20 | Pairing display | W | §4 |
| 91:21 | Identify | W | §4a |
| 91:30 | Curve state | R N | §5 |
| 91:31 | Set curve | W | §5 |
| 91:32 | Conditional mode | W | §5 |
| 91:33 | Conditional power or mode | W | §5 |
| 91:50 | Cooperative Auto profile | R | Internal probe after capability 256 |
| 91:51–59 | Cooperative Auto | Private | [Companion verbs and session](COOPERATIVE_AUTO.md) |

An unavailable value or a read of a write-only property returns `-4004`.
Writing a read-only property returns `-4002`. An unknown ID returns `-4001`
on GET and `-4003` on SET. Supported writes can also return `-4003` for
an unsupported feature, `-4004` for an unavailable operation, `-4005` for
invalid input or `-4006` for a stale generation or revision.

The MCU sends extension reports separately from ordinary property reports,
at least 200 ms apart. Missing readings do not generate a synthetic zero.

## 4. Pairing code

| SET payload after `down set_properties 91 20` | Display |
| --- | --- |
| `"<timeout_s>,<manual>,<payload>"` | Pairing page |
| `"<timeout_s>"` | Timer on the main screen when bit 32 is set |
| `""` | Hide the pairing page or timer |

The timeout is 1–900 s. A full request includes 11 or 21 manual-code digits
and an `MT:` payload of at most 64 bytes subject to QR capacity. An invalid
request or a payload that does not fit returns `-4005`. Smartmi can show the
QR for a 21-digit code but has no gesture to reveal the digits.

A controller that opens a window with its own passcode displays the code
itself. The ESP32 sends a timer when supported and dismisses it on closure.
A code and timer replace one another. Expiry, reset or disarming clears
either. A fault or open door dismisses a code. A timer can reappear when
the main screen returns. Pairing data is write-only and kept in RAM.

## 4a. Identify

`down set_properties 91 21 <seconds>` accepts an integer from 0 to 600 on
a peer advertising bit 64. Zero stops Identify. A positive duration starts
or restarts a 500 ms on / 500 ms off blink. Update, fault, door and pairing
pages keep their own brightness. Fan demand and mode stay unchanged.

3H requests a chirp at the start, even with button sounds disabled, except
during MCU update hold. The other four MCU applications have no buzzer
output. The ESP32 tracks Matter `IdentifyTime` locally. Disarming and reset
also stop the panel effect.

## 5. Curves

With project MCU 0.9.1, the 3H exposes `91:30` even with `curve_active=0`.
That release leaves the curve disabled and its four other applications
omit the curve state. The forced simulation configuration uses synthetic anchors.

The [Cooperative Auto simulation](../sim/cortexsim/test_cooperative.py)
uses a [separate MCU revision](../sim/cooperative/mcu-revision.txt).
All five models report active curves and both parameter sets there.
The [ESP32 adapter](../main/autocurve_link.c) checks mask `0x02` in
`91:2` for curve support. [AutoCurve](AUTO_CURVE.md) explains synchronization.

Modes use 0 Auto, 1 Sleep, 2 Favorite and 3 Manual. The [ordinary MIIO mode path](../main/purifier_wire.h) is `2:5` on 3H and Smartmi and `2:4` on Elite, 4 and 4 Pro.
Mode 3 corresponds to Preset in Matter. Set 0 is Auto and set 1 is Sleep.
Booleans are 0/1. An absent optional value is `-`.

| Id | Value |
|---|---|
| 91:31 W | `"<set>,<rev>,<gamma_x100>,<offset>,<cap>"` |
| 91:32 W | `"<mode>,<expect_gen>,<require_set>,<require_rev>,<start>"` |
| 91:33 W | `"<expect_gen>,<power>,<mode>"`, `power` and `mode` may be `-` |
| 91:30 R N | `"<power>,<mode>,<mode_gen>,<last_mode_cause>,<curve_active>,<auto_rev>,<auto_gamma_x100>,<auto_offset>,<auto_cap>,<sleep_rev>,<sleep_gamma_x100>,<sleep_offset>,<sleep_cap>,<pm25_avg_x10>,<curve_target>,<ramp_cmd>"`, `pm25_avg_x10` may be `-` |

- `91:30` reports changes to the first 13 fields and every accepted `91:31`.
  A GET also returns the three running values.
- `91:31` and `91:32` require the curve capability. Other peers refuse
  those writes with `-4003` and leave mask `0x02` clear.
- `91:33` requires the current generation and at least one of power and mode.
  All five MCU applications implement this operation. On MCU 0.9.1 only
  the 3H exposes its generation via `91:30`. The current ESP32 uses
  ordinary writes without an eligible session and a state report.
  Smartmi rejects Manual.
- Each accepted ordinary power or mode request increments the wrapping
  16-bit generation, even for an unchanged setting. A successful `91:33`
  increments it once.

## 6. Panel requests

An armed controller with a local commissioning gesture can issue
`event_occured 91 1`. Only one request can be pending. The MCU sends it
up to three times at least 1 s apart. The ESP32 replies `ok` on admission
or `error` on refusal, for example when a window is already open or the
controller has no free slot. The reply does not convey a detailed reason.
The 3H factory-reset gesture uses the separate `restore` command.

## 7. Firmware update of the MCU

The [purifier sender](MCU_UPDATE.md) supports all five models. On the 3H
it uses `down update_fw` and XMODEM. After restart the ESP32 repeats the
probe and checks the reported version (`91:5`) against the expected version
when available. On 3H it also checks the length and CRC (`91:4`) from the
stored header. The MCU does not recompute the CRC on this read. A stock MCU
supplies `mcu_version` without extension data.
See [post-transfer checks](MCU_UPDATE.md#after-the-transfer) for the outcome
of each case.

An ESP32 [update progress message](UPDATE_PROGRESS.md) uses
`down MIIO_net_change updating <percent>` with a value from 0 to 100.
Receiving that message alone does not start a controller update.

## 8. Ordinary MIIO properties

Ordinary properties carry power, mode, speed, panel settings and sensor
values. [Property numbers and ranges](../main/purifier_wire.h) depend on the
selected model. The ordinary `model`, `mcu_version`, `time posix`, network
and `restore` lines have their stock meanings.

## 9. Limits

Service 91 has no EEPROM backup query, generic button stream, remote MCU
factory-reset command or firmware chunk transfer. Polling and the probe
handle liveness and capabilities. The reserved panel event, ordinary 3H
`restore` and dedicated MCU updater have distinct roles.

## 10. Examples

The following synthetic exchanges illustrate probing, a stale conditional
write, a change report and a refused commissioning request. The curve
example assumes the forced simulation configuration.

```text
get_down
down get_properties 91 1
result 91 1 0 1
ok
get_down
down set_properties 91 32 "0,7,0,3,0"
result 91 32 -4006
ok
properties_changed 91 30 "1,0,8,1,1,3,100,0,5,1,100,0,5,123,640,640"
ok
event_occured 91 1
error
```

Stock v17 replies to the probe with `result 91 1 -4001`.

## 11. Verification

The [ESP32 host suite](../tests/miot_ext_test.c) exercises extension
handling. The [MCU reference tests](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/v0.9.1/docs/MIIO_EXTENSIONS.md#tests)
cover the controller side. [Hardware checks](HIL_TESTING.md) address the
actual panel, timing and Matter controller.
