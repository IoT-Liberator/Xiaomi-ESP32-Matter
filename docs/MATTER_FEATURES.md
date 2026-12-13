# Matter 1.6 feature wave — development 0.3.0

This implementation is natively built and host-tested. Commissioning, subscriptions, group commands, scheduling and OTA behavior on an actual purifier/controller still require HIL. Physical speed, acoustic and electrical calibration is explicitly deferred. The existing pinned Matter 1.6 / IDF 5.5.5 pair is unchanged; no draft Matter 1.7 behavior is advertised.

## Standard clusters

| Endpoint | Addition | Behavior |
|---|---|---|
| 0 | Time Synchronization + TimeZone feature | Controller UTC/TZ/DST tables; platform SNTP is bridged into time-source/granularity reporting. No NTP-client feature or IANA timezone database is claimed. |
| 1 | FanControl.Step | Direction Up/Down, Wrap, LowestOff; uses confirmed Favorite step or the provisional RPM-derived step. A busy/unavailable readback rejects the command. |
| 1 | FanControl.Wind | WindSupport is SleepWind alone. WindSetting is SleepWind if and only if the MCU is on and in Sleep (not under the external Auto). Writing SleepWind selects Sleep; writing 0 while Sleep runs selects Auto, otherwise it changes nothing. FanMode in Sleep stays as before (Auto where the night curve runs, otherwise Low). |
| 1 | Identify | The panel identifies: 91:21 to an MCU with capability 64 ([MIIO_EXTENSIONS.md](MIIO_EXTENSIONS.md)), a short beep and the display blinking for IdentifyTime seconds (at most 600), 0 stops. The MCU does not report what is left, so the ESP32 follows the cluster's own count and sends it again when a client restarts it. TriggerEffect identifies for 1 s (Blink) or 2 s (the others). An MCU without the bit, and the plain MIIO image, do nothing. |
| 1 | HEPA Filter Monitoring | Remaining condition from STM32 `4:3`, decreasing direction; Warning at 1–10%, Critical at 0%. These are application service thresholds. Unavailable source returns Failure for the non-nullable condition/change attributes. |
| 1 | Operational State | Stopped/Running from confirmed power; raw MCU faults produce vendor errors `0x81`–`0x85`; an open filter door (15:5, polled) is vendor error `0x86` "Filter door open" while no fault is present and clears when the door closes; `0x80` is a vendor state for unavailable telemetry. No filter-reset command or motor interlock override. |
| 1 | Groups | Standard group membership and secured group-command dispatch through the existing OnOff/control handlers. The controller must provision group keys/access. |
| 1 | Binding + PM2.5 client | One explicitly configured unicast external PM2.5 source, used only by logical ModeSelect mode 4. |
| 2 | AirQuality | All six categories enabled, derived from the internal PM2.5 sample with a selected regional band policy. Unknown on invalid/expired PM. |
| 2 | PM1 and PM10 Concentration Measurement | Numeric measurement in µg/m³, in every image. MeasuredValue is 91:10 / 91:11 of the MCU, which only the original Plantower sensor reports (capability 4); null otherwise, and null with PM2.5 while the particle sensor is faulty (91:3). |
| 5 | Electrical Sensor: PowerTopology, Electrical Power Measurement, Electrical Energy Measurement | Whole-node AC active-power estimate in mW and boot-session cumulative imported energy in mWh. Accuracy metadata says `Measured=false`; voltage/current/reactive power are not advertised. |
| 6-12 | Auto curve profiles, image built with the MIIO extensions (`CONFIG_MCU_MIIO_EXT`) only: Mode Select on 6, 7, 10, 11, 12; On/Off Plug-in Unit with Identify, Scenes Management, Groups and On/Off (Lighting) on 8 and 9 | The profiles and the Away and Night switches of [AUTO_CURVE.md](AUTO_CURVE.md), "Matter endpoints". The selectors require Manage, checked by the application. |

ModeSelect modes are 0 Auto, 1 Sleep, 2 Favorite, 3 Preset, 4 Auto external. Mode 4 runs in ESP32; the STM32 uses Favorite while external control is active. Selecting it requires a valid external source and does not itself power on the purifier. Physical or Matter manual control exits external mode and holds schedules for 30 minutes. STM32 remains the motor/safety authority.

## Provisional linear model

With `R = clamp(measured_RPM / full_RPM, 0, 1)`:

- PercentCurrent = nearest integer `100 * R` (minimum 1 for a nonzero rotor); SpeedCurrent = `ceil(15 * PercentCurrent / 100)`.
- NoiseIndex = PercentCurrent. This is a relative index, **not dB, dBA, sound power or a calibrated loudness measurement**.
- ActivePower = `standby_mW + R * (full_power_mW - standby_mW)` while powered on; standby_mW while powered off. A coasting rotor still has nonzero speed/noise even after power-off.

Initial constants are 2150 RPM (the MCU's top speed: favorite 14 and High, so the fan at full speed reads 100%; a saved 3000, the earlier default, is read as 2150), 38,000 mW full power and 0 mW standby. The 38 W nominal rating is published by [Xiaomi](https://www.mi.com/global/support/article/KA-04677/). Zero standby is an explicit temporary assumption. All three constants are writable and persisted; changing them does not turn estimates into measured electrical/acoustic telemetry.

A valid link, power and RPM sample are required. Current values become unavailable when these inputs expire; zero is not substituted for missing telemetry. The existing 180-second UART cache lifetime remains a development policy requiring HIL assessment.

Energy uses trapezoidal integration of valid power estimates, excludes intervals above 5 seconds or adjacent invalid samples, and saturates instead of wrapping. Cumulative energy resets on boot, with reset/start system time 0 and end time in monotonic milliseconds. The covered-duration counter exposes how much time actually entered the sum; this is not a billing meter or a complete consumption history. EEM updates at most once per minute, and preserves the last historical snapshot across missing data.

## PM category and averaging policy

Vendor attribute 22 selects the band table explicitly; it does not infer geography or claim a standard HomeLocation extension:

- 0: European PM2.5 bands 0–5, 6–15, 16–50, 51–90, 91–140, above 140 µg/m³, from the [EEA index](https://airindex.eea.europa.eu/AQI/?webgl=0). This application rounds half-up to whole units before lookup.
- 1: US PM2.5 breakpoints 0–9.0, 9.1–35.4, 35.5–55.4, 55.5–125.4, 125.5–225.4, above 225.4 µg/m³, following [EPA's 2024 table](https://aqs.epa.gov/aqsweb/documents/codetables/aqi_breakpoints.html). Concentration is truncated to tenths before lookup.

Both map in order to Matter Good/Fair/Moderate/Poor/VeryPoor/ExtremelyPoor. These are instantaneous PM-only categories, **not the official multi-pollutant EEA index, US 24-hour AQI or a numeric regulatory AQI**. External sensor readings never replace the internal sensor's endpoint 2 telemetry.

The mean and peak attributes use 60 nominal one-second snapshots, including held UART values between polls. A gap above 1.5 seconds or invalid input resets the window; sub-0.5-second duplicate sampling is ignored. This is a nominal one-minute sample window with scheduler-jitter tolerance, not 60 independent measurements or an hourly regulatory average.

## External binding

Both nodes must belong to the same fabric. Give the purifier node permission to read/subscribe to the sensor's PM2.5 cluster in the sensor ACL, preserving existing administrator ACL entries. Then configure the purifier's Binding table with one unicast entry for local endpoint 1 and cluster `0x042A`. Multiple matching bindings, missing cluster filters and multicast sources are not eligible for automatic selection.

Example after separately authorized commissioning, assuming purifier node `0x1234`, sensor node `0xBEEF`, sensor endpoint 2 and fabric index 1:

```sh
# Read first; the Binding write replaces that fabric's list. Preserve any entries you still need.
chip-tool binding read binding 0x1234 1
chip-tool binding write binding '[{"fabricIndex":1,"node":48879,"endpoint":2,"cluster":1066}]' 0x1234 1
chip-tool modeselect change-to-mode 4 0x1234 1
```

The owned ReadClient establishes CASE and subscribes with requested intervals 1–30 seconds. Nullable/non-finite/out-of-range PM or units other than µg/m³ are unusable. Successful subscription heartbeats refresh unchanged data; 90 seconds without a confirmed active subscription report expires it. Reconnection invalidates both value and unit until a new report; individual attribute errors invalidate only the affected field. Binding/fabric removal is checked before every use, and obsolete clients are cancelled outside callbacks.

External control uses PM bands ending at 15, 35, 55, 125 and 225 µg/m³ with target steps 1, 3, 6, 9, 12 and 15, ±2 µg/m³ hysteresis and at least 30 seconds between level changes. These are provisional control thresholds, independent of the display category policy. Faults, unavailable telemetry and busy UART suspend writes; target mode/level must be observed before another adjustment.

Once the source expires, fallback remains latched until native Auto mode 0 is read back. There are at most three accepted fallback attempts, at least 15 seconds apart. Queue acceptance alone is never success. Failure/degraded-link state remains visible through attribute 24; a desynchronized transport cannot promise a successful fallback and needs recovery. A recovered PM source does not silently resume external control after fallback; explicitly select mode 4 again. Manual control can cancel pending fallback.

## Local schedules

Four persisted slots use controller-supplied Time Synchronization LocalTime, including TZ/DST. They are disabled by default. Rules execute only in their exact local minute, with no missed-job catch-up. The initial boot/recovery minute is skipped; a monotonic local-minute high-water mark prevents replay during backward clock corrections or repeated DST minutes. Queue-busy attempts may retry within the same minute. The lowest slot wins if multiple rules overlap.

Physical changes that differ from pending command targets and accepted Matter fan/power/mode commands hold schedules for 30 minutes. Readback matching an expected automation target is not treated as manual input. Schedules and external mode share the existing serialized/rate-limited UART queue.

Each rule is a writable uint32:

| Bits | Meaning |
|---|---|
| 31 | Enabled |
| 24–30 | Monday–Sunday mask |
| 15–23 | Reserved, must be zero |
| 14 | Power on |
| 11–13 | Mode 0–4 |
| 0–10 | Minute of day 0–1439 |

Rule 0 disables a slot. Enabled rules require at least one weekday and a supported mode. For example, every day at 08:00, power on/native Auto is `0xFF0041E0`; every day at 22:00, power on/Sleep is `0xFF004D28`. These values configure future physical actions: apply only as part of the later authorized device tests. Rule/modeled-coefficient updates validate and commit to NVS before changing the in-memory configuration.

## Development vendor attributes

Cluster `0xFFF20000`, endpoint 1. Attributes 0–7 retain their existing IDs. All numeric IDs below are decimal.

| ID | Type/access | Meaning |
|---|---|---|
| 8 | u16 RW | Full-scale RPM, 100–10000; default 2150 |
| 9 | u32 RW | Full power mW, 1–100000; default 38000 |
| 10 | u32 RW | Standby mW, no greater than full power; default 0 |
| 11 | nullable u8 RO | Relative NoiseIndex 0–100 |
| 12 | bool RO | Estimates flag, always true |
| 13 | nullable float RO | Usable external PM2.5 µg/m³ |
| 14 | bool RO | External mode selected, including pending fallback |
| 15 | bool RO | Power estimate currently valid |
| 16–19 | u32 RW | Schedule slots 0–3 |
| 20 | nullable float RO | Internal PM mean over 60 snapshots |
| 21 | nullable float RO | Internal PM peak over the same window |
| 22 | u8 RW | Explicit region band policy: 0 EEA, 1 US |
| 23 | u64 RO | Boot-session energy integration coverage, milliseconds |
| 24 | u8 RO | Automation: 0 inactive/native/manual, 1 external, 2 fallback pending, 3 fallback blocked/degraded |

These are development attributes under a test VID, not certified standard extensions. Calibration and schedules persist across ordinary reboot; external-control activation and energy totals do not. Physical qualification, controller UX, heap headroom and full Matter conformance remain outstanding.

## Module ownership (PR #7 fix pass)

`purifier_sample.h` and `purifier_model` own neutral telemetry types and pure conversions.
`purifier_settings` owns NVS calibration, air policy and schedules. `PurifierAutomation` owns
manual hold, expected readback, external-auto fallback and schedule-clock state through an
injected I/O interface; host tests execute its transitions without ESP-Matter.
`matter_features` adapts clusters, time and binding to that controller. `matter_electrical`
owns EPM/EEM registration/reporting and energy integration state. `vendor_contract.h` is the
shared attribute/command/lifecycle schema, and `matter_vendor` alone registers vendor
attributes. The numeric wire IDs, defaults and persistence keys are unchanged.

`xiaomi_rpc` owns shared JSON validation, dispatch and UART admission. LAN owns discovery,
packet authentication, replay and sockets; Cloud supplies its authenticated origin explicitly.
The transport snapshot copies all requested cache entries and captures its reference clock
under one UART lock, before typed mapping and expiry checks.
