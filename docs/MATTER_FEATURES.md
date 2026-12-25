# Matter capabilities in 0.9.2

[Choose a build](PRODUCTS.md) · [Install an update](OTA.md) · [Robot mapping](../robot/docs/RVC_MAPPING.md) · [Test coverage](VALIDATION.md)

**What appears in your home app depends on the controller.** Standard clusters describe interoperable controls and readings. Vendor settings need a controller that understands this firmware's cluster. A property available over Xiaomi miIO may have no Matter equivalent.

## What you can control

| Function | What the firmware exposes | Requirement or limit |
| --- | --- | --- |
| Purifier power and fan | Standard On/Off, Fan Control with speed, percent, Step and Sleep Wind, and Mode Select | Five purifier profiles. The MCU enforces motor safety. |
| Air and climate | Air Quality category, PM2.5, PM1 and PM10 in µg/m³, temperature and relative humidity | All five. PM1 and PM10 exist only [where the sensor supplies them](#pm1-and-pm10). Air Quality follows the internal PM2.5 reading. |
| Filter and faults | HEPA condition and warnings, Operational State and errors | All five expose the clusters. The 4 and 4 Pro read the filter tag, and report a missing one as an error. On Elite and Smartmi the filter data needs the project controller and a readable tag. Faults and door contact depend on the controller. |
| Power and energy | Active power and cumulative imported energy | Estimates from RPM. Energy restarts at zero on boot. |
| External Auto | Standard Binding and PM2.5 client | One eligible unicast sensor, valid units and fresh reports. |
| Child lock, display and buzzer | Read and write through the purifier vendor cluster | A generic fan tile may not display these controls. |
| Purifier schedules | Four persistent vendor rules with local time from Matter | Time zone and clock required. Rules start disabled. |
| AutoCurve | Profile selectors, vendor status and context rules on all five purifiers | They act when the controller publishes the curve capability. |
| Robot cleaning | RVC Run Mode, Clean Mode, Pause, Resume, Go Home and Identify | MJSTG1 FULL. Route and suction have separate selectors. |
| Robot monitoring | Operational State, fault and completion events, battery and charging | A command response confirms queue admission. Observe the reported state for the result. |
| Firmware updates | Standard Matter OTA Requestor on all six models | Signed, newer, matching project. The one-boot backup uses a separate authenticated LAN operation. |
| LAN administration | Shared vendor command for the device's primary miIO credential | Existing CASE session, Administer privilege and a timed invoke. See [access and persistence](MIIO_LAN_TOKEN_MATTER.md). |

## Differences between purifiers

| Model | Speed settings above Off | Mode Select | Door contact mapped | Default RPM at 100% |
| --- | ---: | --- | --- | ---: |
| 3H · mb3 | 15 | Auto, Sleep, Favorite, Preset, Auto external | Yes | 2150 |
| Elite · meb1 | 15 | Same five modes | No | 1700 |
| 4 · mb5 | 12 | Same five modes | Yes | 2000 |
| 4 Pro · vb4 | 12 | Same five modes | Yes | 1650 |
| Smartmi · za1 | 15 | Auto, Sleep, Favorite, Auto external | No | 2150 |

The four additional profiles run against simulated controllers. This table describes the ESP32 implementation. Hardware results for the 3H do not establish compatibility with another board.

## What remains to implement

| Area | Missing from Matter | Available today |
| --- | --- | --- |
| Purifiers | Numeric regulatory AQI, automatic region selection through Home Location | Six PM2.5 categories. The vendor AirPolicy setting selects European or US bands. |
| Purifiers | Filter reset through Matter, direct motor RPM target | Read filter life, change fan steps and read actual RPM. Motor interlocks remain with the MCU. |
| Purifiers | Measured electrical or acoustic telemetry | Estimated watts, session energy and relative noise index. Changing coefficients cannot add measuring hardware. |
| MJSTG1 | Service Area, rooms, maps, cleaning zones, task countdown and phase list | Auto, Edge and Spot routes, Idle, return to charger and task completion events. |
| MJSTG1 | Water level, consumables, statistics, DND, volume, language and manual steering in Matter | The [MIoT RPC interface](../robot/docs/MIOT_RPC.md) covers these settings and readings. The firmware does not export maps or cleaning history. |

**Implemented, still to verify on hardware.** These include the new administrative command through a real Matter controller, external PM2.5 automation, group operation, time-zone scheduling and successful autonomous docking. Earlier 3H and MJSTG1 builds ran on appliances. Exact 0.9.2 release binaries have no physical validation. Development attestation is intentional.

## Standard clusters

| Endpoint | Purifier behavior |
| --- | --- |
| 0 | Root node, network commissioning, OTA Requestor and Time Synchronization with Time Zone. The controller supplies UTC, zone and DST tables. |
| 1 | Air Purifier with On/Off, Fan Control, Mode Select, Identify, HEPA Filter Monitoring, Operational State, Groups, Binding and PM2.5 client. The vendor cluster also lives here. |
| 2 | Air Quality, PM2.5, PM1 and PM10. [PM1 and PM10](#pm1-and-pm10) only where the sensor supplies them. The 60 s average needs a controller with the curve capability, and is null otherwise. |
| 3 and 4 | Temperature on 3, relative humidity on 4. |
| 5 | Power Topology, Electrical Power Measurement and Electrical Energy Measurement. |
| 6, 7, 10, 11, 12 | [AutoCurve](AUTO_CURVE.md) selectors for home, sleep, away, custom gamma and custom offset. They are on all five purifiers and absent in safe mode. |

The firmware disables endpoints 8 and 9 after initialization so home apps do not show Away and Night as additional sockets. The context rules can still change those states. Profile writes require Manage access. Identify can blink the panel on a compatible MCU. Only the 3H controller also chirps at the start. HEPA warnings begin at 10% remaining and become critical at 0%.

Mode IDs are 0 Auto, 1 Sleep, 2 Favorite, 3 Preset and 4 Auto external. Smartmi omits 3 and retains 4. Step supports direction, wrap and LowestOff. Sleep Wind selects Sleep. Clearing it while in Sleep selects Auto. The external mode uses Favorite on the MCU and does not power on the purifier by itself.

### Robot endpoint

MJSTG1 uses endpoint 1 for the Robotic Vacuum Cleaner device type. Run Mode selects Auto, Edge, Idle or Spot. Clean Mode selects Quiet, Standard, Medium or Max. The Mop tag follows the installed mop module. The robot refuses suction changes while running or paused. Power Source carries battery and charge information. See the [RVC command and event mapping](../robot/docs/RVC_MAPPING.md) for allowed states and errors.

## Provisional linear model

With `R = clamp(measured_RPM / full_RPM, 0, 1)`:

- PercentCurrent = nearest integer `100 * R` (minimum 1 for a nonzero rotor); SpeedCurrent = `ceil(levels * PercentCurrent / 100)`.
- NoiseIndex = PercentCurrent. This is a relative index, **not dB, dBA, sound power or a calibrated loudness measurement**.
- ActivePower = `standby_mW + R * (full_power_mW - standby_mW)` while powered on; standby_mW while powered off. A coasting rotor still has nonzero speed/noise even after power-off.

The profile defaults above come from [purifier_settings.h](../main/purifier_settings.h). All profiles start with an illustrative full-power value of 38,000 mW and standby of 0 mW. The three coefficients are writable and persist across restarts.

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

External control uses PM bands ending at 15, 35, 55, 125 and 225 µg/m³ with target steps 1, 3, 6, 9, 12 and 15 on 15-step models or 1, 3, 5, 7, 10 and 12 on 12-step models, ±2 µg/m³ hysteresis and at least 30 seconds between level changes. These are provisional control thresholds, independent of the display category policy. Faults, unavailable telemetry and busy UART suspend writes; target mode/level must be observed before another adjustment.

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

Rule 0 disables a slot. Enabled rules require at least one weekday and a supported mode. For example, every day at 08:00, power on/native Auto is `0xFF0041E0`; every day at 22:00, power on/Sleep is `0xFF004D28`. Rule/modeled-coefficient updates validate and commit to NVS before changing the in-memory configuration.

## Development vendor attributes

Cluster `0xFFF2FC00`, endpoint 1. The attribute numbers below are decimal. Schedule and calibration settings persist across reboots.

| ID | Type/access | Meaning |
|---|---|---|
| 0–1 | bool, u8 RW | Child lock and display brightness (0 bright, 1 dim, 2 off) |
| 2–5 | nullable RO | Filter life, filter hours, motor RPM and MCU fault |
| 6–7 | bool RO | Core telemetry valid and speed estimate valid |
| 8 | u16 RW | Full-scale RPM, 100–10000, defaults by model above |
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
| 25 | nullable bool RW | Buzzer |
| 26–35 | RO | [Transport counters, readback age and lifecycle state](LIFECYCLE_RECOVERY.md) |
| 36–39 | RO | AutoCurve desired and applied state, pending update and error |
| 40–43 | u32 RW | Context rules, Manage access required |
| 44 | string RO | Serial number of the particle sensor, 20 hexadecimal digits, empty while unknown |
| 45 | string RO | Version of the project MCU firmware, empty with the original one |
| 46 | string RO | Kind of the particle sensor, `H42`, `H43` or `H44`, empty while unknown |
| 47 | nullable u16 RO | Speed of the particle sensor's own fan, in the sensor's units, H42 only |
| 48 | nullable u16 RO | Target RPM on 3H, 4 and 4 Pro. The measured RPM is attribute 4. |
| 49 | nullable u16 RO | Days until the filter is worn, on 4 and 4 Pro |
| 50 | nullable bool RW | Ionizer setting on 4 and 4 Pro, plasma on Elite. Null on 3H and Smartmi, where a write is refused. |

The [purifier schema](../main/vendor_contract.h) defines the numeric IDs. The robot shares the administrative command only. See [purifier registration](../main/matter_runtime.cpp), [feature handlers](../main/matter_features.cpp) and [robot registration](../robot/main/matter_rvc.cpp) for the corresponding implementations.

## PM1 and PM10

An H42 or H44 particle sensor measures PM1, PM2.5 and PM10. An H43, as in many a
3H, measures PM2.5 alone. The two clusters exist on endpoint 2 only for a sensor
that supplies them, so that no controller shows an attribute without a value.

The node is built before the controller of the purifier has answered. The ESP32
therefore stores what the sensor supplies (NVS `purifier`, `particles`) and uses
it at the next start. A unit it knows nothing about has neither. When readings
come for a minute, it stores that and restarts once. An H43 in place of another
sensor takes both away in the same way. The ESP32 learns of a new sensor within
two to three minutes. It does not restart during a pairing, an update or a trial image.
Readings that stop, for example with the fan off, change nothing.
