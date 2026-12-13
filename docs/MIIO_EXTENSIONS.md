# MIIO extensions

Status: draft 1, 2026-12-09. Shared contract for the STM32 firmware
(`mcu/crates/miio-device`, `link-service`) and the ESP32 firmware (`main/miot_protocol.c`,
`miot_map_3h.c`, `autocurve_link.c`). A change to this file is agreed by both sides before either
implements it.

Decisions behind it (owner, 2026-12-09): an earlier binary link between the two firmwares was
replaced by these extensions before 1.0; losing its frame CRC and retransmission is accepted.

Service number (owner, 2026-12-11): the extensions live in MIoT service **91**, not 16, so that
they keep clear of the services of the other devices we will support. Property, action and event
ids are unchanged; only the service moved. An MCU or ESP32 of service 16 and one of service 91
do not arm with each other: each falls back to stock MIIO.

## 1. Principles

1. The stock grammar is the only grammar: `get_down`, `down get_properties`, `down set_properties`,
   `down action`, `result`, `properties_changed`, `event_occured`, `ok`, `error`. No new verb, no
   new `down` kind, no binary framing. Everything new is a property, an action or an event of
   **service 91**, which the stock v17 MCU and the `zhimi.airpurifier.mb3` schema do not use.
2. A stock peer sees stock traffic. Until the extension is *armed* (§2) the MCU sends nothing of
   service 91, so the stock ESP32 next to our STM32 is unaffected. The stock v17 MCU answers a
   service 91 id with its usual not-found code, so our ESP32 next to it is unaffected too.
3. [AUTO_CURVE.md](AUTO_CURVE.md) section "The curve writes on the wire" is the normative text
   for the checks of the curve writes and their order; this document defines only their encoding.
4. Existing MIIO lines keep their meaning: MIIO_PARITY.md stays valid in full.

## 2. Capability probe and arming

- The ESP32 reads `91 1` (`down get_properties 91 1`) after every `model` line it accepts from
  the MCU and once after its own start.
- Our MCU answers `result 91 1 0 <ext>` with `<ext>` = 1 for this document. Any other answer
  (negative code, `error`, no answer within the normal reply timeout) means plain MIIO: the ESP32
  uses no other id of service 91 and reports the features of §3–§6 as unavailable.
- The MCU is **armed** from the moment it answers that read. It is disarmed by its own reset and
  after 3 s without any reply to `get_down` (peer lost); then it sends its identity lines again
  (`model` first), as after a restart, so the ESP32 probes again and re-arms it. Disarmed, it sends no `91 x` in
  `properties_changed`, sends no `event_occured 91 x`, and hides a pairing code it shows.
  Reads and writes of service 91 are answered whether armed or not.
- The ESP32 treats a new `model` line as an MCU restart: it probes again and repeats state the
  MCU holds only in RAM (pairing code of an open window, network state, update percentage).
- An older STM32 build may offer the earlier binary link with a line of its own. A new ESP32
  answers that line with `error`, which the older build takes as a refusal and stays on MIIO. A
  new STM32 never sends it.

## 3. Service 91 properties

R = GET answers a value, W = SET applies it, N = in `properties_changed` while armed.
Integers are `%d`; strings are quoted. A quoted value never contains `"` or a control byte.

| Id | Name | Access | Value |
|---|---|---|---|
| 91:1 | extension version | R | `1` |
| 91:2 | capabilities | R | bit mask: 1 pairing code, 2 curves, 4 PM1.0/PM10, 8 sensor fan speed, 16 sensor serial, 32 window timer (§4), 64 identify (§4a) |
| 91:3 | fault mask | R N | 0–65535, bit *n* = `FaultCode` *n* active (numbering: 0 MotorStall, 1 MotorLatched, 2 PmSensor, 3 ThSensor, 4 FilterTag, 5 Nvm, 6 WatchdogReset, 7 Internal) |
| 91:4 | running image | R | `"<len>,<crc32>"`: decimal length and 8 lower-case hex digits, from the header of the primary slot |
| 91:5 | firmware version | R | `"<major>.<minor>.<patch>+<build>"`, `build` as 8 lower-case hex digits |
| 91:6 | MCU unique id | R | 24 lower-case hex digits |
| 91:10 | PM1.0, µg/m³ | R N | -4004 without a reading or on a sensor that has none |
| 91:11 | PM10, µg/m³ | R N | as 91:10 |
| 91:12 | particle sensor fan speed, rpm | R | -4004 where the sensor does not report it |
| 91:13 | particle sensor serial | R | string, -4004 until the sensor answered |
| 91:20 | pairing code | W | §4 |
| 91:21 | identify | W | §4a |
| 91:30 | curve state | R N | §5 |
| 91:31 | set curve | W | §5 |
| 91:32 | set mode if | W | §5 |
| 91:33 | set if generation | W | §5 |

A GET of a W-only id answers -4004. A SET of an R-only id answers -4002. An id of service 91
not in this table answers -4001 (GET) or -4003 (SET).

Result codes are the stock ones (MIIO_PARITY.md) plus one:

| Refusal | MIIO code |
|---|---|
| `Unsupported` | -4003 |
| `OutOfRange`, `TooLarge` | -4005 |
| `Busy`, `BadState`, `Denied`, `NotReady` | -4004 |
| `Stale` | **-4006** (new) |

Sizes. Every service 91 value fits the ESP32's `MIOT_VALUE_MAX` (127 bytes with the quotes), so
no buffer grows there. The quoted value the MCU keeps for a SET rises from 32 to 96 bytes
(`TEXT_MAX`), for 91:20.

Reports. The N properties of service 91 go out in a `properties_changed` line of their own, never
mixed into the stock line (which already carries 20 properties; the ESP32 accepts 21 per line).

## 4. Pairing code

- Show: `down set_properties 91 20 "<timeout_s>,<manual>,<payload>"`.
  `timeout_s` 1–900; `manual` 11 or 21 digits; `payload` the `MT:` string, at most 64 bytes
  (the standard code is 22), which contains no comma. The checks are those of `link-service/src/qr.rs`: a bad timeout or
  manual code is -4005, a payload the screen cannot draw is -4005.
- Timer alone: `down set_properties 91 20 "<timeout_s>"`, to an MCU with capability 32 only.
  An admin opened the window ("turn on pairing mode" in Apple Home, for one) with a passcode it
  drew and shows itself; the unit does not know it. The MCU keeps its normal screen and shows the
  time left under a Matter mark: no pairing screen, no code (the owner's choice, 2026-12-09).
  `timeout_s` 1–900; the ESP32 sends 900, the longest an admin may ask for, and hides it when
  the window closes. An MCU without capability 32 is sent nothing for such a window, and a code
  it shows is hidden. A code and a timer replace each other. An open door or a fault removes a
  code for good; the timer comes back with the main screen while its time lasts.
- Hide: `down set_properties 91 20 ""`. Always 0. It hides a code or a timer.
- The MCU hides and wipes the code by itself when the time runs out, when it is disarmed (§2)
  and on reset. There is no session id: the ESP32 sends the code again after an MCU restart
  (§2) with the time that is left.
- The code is never readable and never logged (S10).

## 4a. Identify

- `down set_properties 91 21 <seconds>`, a plain integer 0–600, to an MCU with capability 64.
  Anything else (out of range, a string, a bool) is -4005; a read is -4004.
- N > 0 starts identify, or starts it again, for N seconds: one short beep at the start, even
  with the buzzer off in the settings (it is an explicit request to find the unit), then the
  panel blinks, 0.5 s lit and 0.5 s dark, also where the setting, Sleep or power off keep it
  dark. Mode and fan do not change. The update, fault and door screens keep their own brightness
  and do not blink; the blinking comes back with the other screens while its time lasts.
- 0 stops at once. Disarming (§2) and reset stop it too.
- The MCU does not report the time left. The ESP32 keeps its own count for Matter `IdentifyTime`
  and sends the controller's `IdentifyTime` on each write or `Identify` command, 0 when it
  ends or on `StopEffect`; a `TriggerEffect` sends 1–2 s.

## 5. Curves

Modes use the MIIO 2:5 codes (0 Auto, 1 Sleep, 2 Favorite, 3 Manual). Sets: 0 Auto, 1 Sleep.
Booleans are 0/1. An absent optional value is `-`.

| Id | Value |
|---|---|
| 91:31 W | `"<set>,<rev>,<gamma_x100>,<offset>,<cap>"` |
| 91:32 W | `"<mode>,<expect_gen>,<require_set>,<require_rev>,<start>"` |
| 91:33 W | `"<expect_gen>,<power>,<mode>"`, `power` and `mode` may be `-` |
| 91:30 R N | `"<power>,<mode>,<mode_gen>,<last_mode_cause>,<curve_active>,<auto_rev>,<auto_gamma_x100>,<auto_offset>,<auto_cap>,<sleep_rev>,<sleep_gamma_x100>,<sleep_offset>,<sleep_cap>,<pm25_avg_x10>,<curve_target>,<ramp_cmd>"`, `pm25_avg_x10` may be `-` |

- Checks, their order and their effects are those of [AUTO_CURVE.md](AUTO_CURVE.md) section
  "The curve writes on the wire", with the code table of §3. A value that does not parse is -4005.
- Every accepted write of 2:2 (power) and 2:5 (mode) adds 1 to `mode_gen`.
- 91:30 goes into `properties_changed` when any field other than `pm25_avg_x10`, `curve_target`
  and `ramp_cmd` changes and after every accepted 91:31, never closer than 200 ms. The three
  running values are read by GET; the ESP32 reads 91:30 at least every 10 s while a curve is
  active.
- An MCU without an active curve answers 91:31 and 91:32 with -4003 and leaves bit 2 of 91:2 clear.

## 6. Panel requests

- Open commissioning: `event_occured 91 1`, only while armed, one at a time, sent again after
  1 s without an answer, three sends at most.
  The ESP32 answers `ok` when it admits the request and `error` when it refuses it (no controller
  slot left, another window or reset pending, Matter not started). The MCU shows the refusal on
  the panel. The reasons are no longer told apart.
- Factory reset from the panel stays the stock `restore` line.

## 7. Firmware update of the MCU

- Entry is the stock path for every image: `down update_fw`, the stock bootloader hand-over and
  XMODEM.
- After the transfer the ESP32 waits for the `model` and `mcu_version` lines, probes (§2) and
  compares 91:4 with the length and CRC of the image it sent, and 91:5 with its version. A stock
  image answers the probe with a negative code: then `mcu_version` alone decides.
- Progress on the screen stays `down MIIO_net_change updating <0-100>`.

## 8. Carried by existing MIIO, no change

Power, mode, levels, favourite, child lock, buzzer, brightness (2:2, 2:5, 2:4, 10:10, 7:1, 5:1,
6:1); PM2.5, humidity, temperature (3:6–3:8); filter life and hours, filter reset as a write of
0 to 9:2; motor speed and target (10:8, 10:9); door (15:5); filter tag (14:1–14:5); network state
and update percentage (`MIIO_net_change`); time (`time posix`); model and version lines; events
9:1, 9:2, 8:1; `restore`.

## 9. Not carried over

What the earlier binary link had and these extensions do not:

| Feature | Reason |
|---|---|
| Handshake, acknowledgements, heartbeat, sessions, link negotiation | the poll every 200 ms is the liveness; §2 replaces capabilities |
| EEPROM backup query | the ESP32 application never used it |
| Button events | the ESP32 application never used it |
| Factory reset command | the MCU acknowledged it and changed nothing |
| Chunked transfer of firmware | was reserved |

## 10. Examples

```
get_down
down get_properties 91 1
result 91 1 0 1
ok
get_down
down set_properties 91 20 "600,34970112332,MT:Y.K9042C00KA0648G00"
result 91 20 0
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

Stock v17 MCU: `down get_properties 91 1` → `result 91 1 -4001`.

## 11. Order of work

1. Both sides add §2–§7, with host tests on these lines.
2. Simulation: Renode (STM32) and the ESP32 emulator run the curve, pairing and update suites
   over MIIO.
3. Both sides delete the earlier binary link, its code and its documents; its rules for the
   curve writes move into AUTO_CURVE.md.
4. Either firmware may be installed first: old with new stays on plain MIIO.
