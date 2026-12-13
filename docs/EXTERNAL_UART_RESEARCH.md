# External R&D: Xiaomi Air Purifier 3H UART compatibility

Date: 2026-09-09. This study combines the local stock ESP32 dump with independent
inspection of the two user-selected ESPHome projects and model specifications.
No device was flashed or operated. External implementation/support reports are
not measurements on the owner's device.

## Source snapshots

| Source | Pinned revision | Role |
|---|---|---|
| [jaromeyer/mipurifier-esphome](https://github.com/jaromeyer/mipurifier-esphome/tree/b319976282e794e2378f57ed013efb6e7c3bd75f) | `b319976282e794e2378f57ed013efb6e7c3bd75f` | Earlier 3H-focused implementation and author's handwritten notes |
| [dhewg/esphome-miot](https://github.com/dhewg/esphome-miot/tree/adbd3bf948447651d66a82eab0807ea192ca858d) | `adbd3bf948447651d66a82eab0807ea192ca858d` | General MIoT transport and explicit mb3 device configuration |
| Stock ESP32 image | Device-specific backup kept offline | Original behavior of the ESP32 image; MCU behavior only indirectly visible |

The earlier project's README states it is unmaintained and directs users to dhewg.
Both projects identify the 3H/mb3 as supported; this provides community compatibility
evidence, not exhaustive hardware qualification.

## What independently agrees with the dump

The recovered CR-terminated ASCII protocol, polling through `get_down`, delivery as
`down set_properties ...`, and inbound `properties_changed`/`result` exchanges agree
with both implementations. The mb3 configuration uses UART TX17/RX16 at 115200.
See [the modern mb3 transport configuration](https://github.com/dhewg/esphome-miot/blob/adbd3bf948447651d66a82eab0807ea192ca858d/config/zhimi.airpurifier.mb3.yaml#L54-L62)
and [line transmission/dispatch](https://github.com/dhewg/esphome-miot/blob/adbd3bf948447651d66a82eab0807ea192ca858d/components/miot/miot.cpp#L243-L247).

The [single-page protocol.pdf](https://github.com/jaromeyer/mipurifier-esphome/blob/b319976282e794e2378f57ed013efb6e7c3bd75f/protocol.pdf)
was rendered and inspected visually. It is handwritten author research, **not an
official MIoT specification**. It depicts the same two exchanges and records:

- Four mode values, including mode 3 for presets.
- A manual favorite index 0–14, distinct from three preset levels.
- `restore` after holding both buttons for five seconds.
- Network-state notifications changing the OLED Wi-Fi icon.
- Repeated `13 9 60` writes, annotated with uncertainty about heartbeat semantics.

The PDF's arrows are sketches of messages/handling, not a timestamped capture.
Its button entry `8:1` should not be assumed to be a writable property merely because
it appears in a combined status table. The MIoT service/property/event schema must
be checked to distinguish these namespaces.

## Reuse behavior, not every implementation shortcut

The modern adapter is valuable evidence for a practical replacement, but it does not
exactly reproduce every stock behavior recovered in Ghidra:

| Topic | Modern adapter | Implication for our Matter implementation |
|---|---|---|
| Queue/transactions | Each `get_down` pops the queue; one boolean tracks action versus other responses | Retain the stock-derived explicit pending operation, identity and deadline model |
| Read/write results | `mrfSet` consumes a value after status 0 even though its comment describes triples | Keep distinct read-result and write-result parsers; do not copy the conflated path |
| Restore | Acknowledges, resets ESPHome preferences, and reboots | Stock has a suppression guard; Matter fabric reset policy is a separate decision |
| Unknown commands | Valid-looking names fall through to `ok` | Do not interpret that as proven command support or successful lifecycle execution |
| Time not ready | Replies `0`; valid calendar output zero-pads the hour | A practical fallback, different from stock formatting/unsynchronized epoch behavior |
| Network state | Remote/API connection maps to `cloud`; Wi-Fi alone maps to `local` | Legacy `cloud` can be a UI compatibility token, not a literal Xiaomi service dependency |
| Initial commands | Enqueues network state, `none`, then MCU-version request | The mandatory ordering comment is for deerma.jsq5, not proof of a mandatory 3H boot order |
| OTA indication | Sends a direct network-state notification when the normal loop stops | Delivery outside normal polling needs separate validation before reuse |

Code anchors: [startup and heartbeat](https://github.com/dhewg/esphome-miot/blob/adbd3bf948447651d66a82eab0807ea192ca858d/components/miot/miot.cpp#L41-L86),
[result parsing](https://github.com/dhewg/esphome-miot/blob/adbd3bf948447651d66a82eab0807ea192ca858d/components/miot/miot.cpp#L290-L340),
[network/time replies](https://github.com/dhewg/esphome-miot/blob/adbd3bf948447651d66a82eab0807ea192ca858d/components/miot/miot.cpp#L349-L379),
[command handling](https://github.com/dhewg/esphome-miot/blob/adbd3bf948447651d66a82eab0807ea192ca858d/components/miot/miot.cpp#L408-L465),
[OTA indication](https://github.com/dhewg/esphome-miot/blob/adbd3bf948447651d66a82eab0807ea192ca858d/components/miot/miot.cpp#L94-L105).
These differences are compatibility/design observations, not a complete upstream bug audit.

The startup snapshot issue is now partly addressed: the modern adapter periodically
batches registered properties marked for polling into `get_properties` requests at
60-second intervals. This is a useful model for recovering state after an ESP restart,
but is not evidence of an instantaneous initial snapshot. Its command-length splitting
also argues for bounded request batches in the Matter transport.

## Source licensing metadata

The earlier repository carries the Unlicense. The modern repository's license file
assigns GPLv3 to its C/C++ runtime files and MIT to Python/other portions. Our repository
carries Apache-2.0. This research records protocol facts and source references; no
upstream runtime code was copied into the Matter runtime. Any future code reuse must
retain the applicable provenance/license handling rather than silently treating all
sources as identically licensed.

## Delegated R&D findings: what closes the mb3 gaps

An independent read-only research agent inspected source/YAML, model-schema versions,
upstream issues, and the protocol reference linked by dhewg. The findings below are
integrated with the parent's stock-binary and implementation cross-check.

### Heartbeat: usable compatibility behavior, narrower semantics

Both implementations arrange a write of **13:9 = 60 about every 60 seconds**, delivered
through the MCU's polling channel. This is now evidence-backed compatibility behavior
for a mb3 profile, rather than an invented periodic write. It is distinct from the
4000 ms RPC deadline. The older source explicitly treats its purpose as uncertain.
[Earlier implementation](https://github.com/jaromeyer/mipurifier-esphome/blob/b319976282e794e2378f57ed013efb6e7c3bd75f/mipurifier.h#L194-L209),
[modern scheduling](https://github.com/dhewg/esphome-miot/blob/adbd3bf948447651d66a82eab0807ea192ca858d/components/miot/miot.cpp#L83-L86).

The [published mb3 v3 schema](https://miot-spec.org/miot-spec-v2/instance?type=urn:miot-spec-v2:device:air-purifier:0000A007:zhimi-mb3:3)
calls it `aqi-updata-heartbeat`, an int32 read/write value in 0–65534, with no specified
unit, expiry deadline or reset consequence. AQI sensor state13:5 and sampling state13:7
are adjacent diagnostics. A [3C-specific report](https://github.com/dhewg/esphome-miot/pull/97)
describes a different heartbeat register controlling PM2.5 sensor-fan sampling; that
is a useful hypothesis for experiments, not an mb3 result. Do not label 13:9 as a
proven whole-MCU watchdog or perpetuate the unsupported “minus 5 every 5 seconds” claim.

Read **15:6 reboot-cause** to distinguish schema values hardware/software/update/dog.
The schema supplies the diagnostic categories; it does not prove what triggers each
category on the owner's MCU. This gives a concrete way to correlate future traces.

### Typed model profile and version boundaries

[MB3_MIOT_RESEARCH_PROFILE.json](MB3_MIOT_RESEARCH_PROFILE.json) preserves 57 properties,
3 actions and 4 events, including type, access, ranges/enums and introduction version.
It is research metadata, not a live driver configuration. Published model entries
are not all automatically proven to belong to the STM32 rather than the gateway.

Raw schema snapshots v1/v2/v3 and SHA256 hashes are saved under
`../Exports/external-research/`. V1 has 55 properties. V2 adds only 15:12 (temperature
unit) and 15:13 (serial number); v2 and v3 definitions otherwise match. These additions
must be optional until observed on this unit. The 2019 ESP build date does not identify
which published MCU/model-schema revision the device implements.

| IDs | Schema meaning/type | Consequence |
|---|---|---|
| 2:1 | uint8 fault: none, m1_run, m1_stuck, no_sensor, error_hum, error_temp | Add fault decoding; retain raw codes and names |
| 2:2 | bool power, read/write/notify | Encode `true`/`false`, not a binary byte |
| 2:4 / 2:5 | levels1–3; modes0–3 | Preserve the fourth mode rather than clamping it to Favorite |
| 3:6 / 3:7 / 3:8 | PM2.5 float / RH uint8% / temperature float°C | Keep typed values and explicit Matter unit conversion |
| 4:3 / 4:5 | remaining percent / used hours | Keep separate counters and units |
| 6:1 | enum0 bright /1 dim /2 off | Not a continuous brightness percentage despite generic unit metadata |
| 10:7 | motor-favorite, int32 300–2300, read/write | Not interchangeable with the favorite index |
| 10:8 / 10:9 | measured speed / set-speed readback, int32 read-only | Neither is automatically a writable speed target |
| 10:10 | favorite-level, int32 0–14, read/write | Candidate for the existing repository's speed-index model |
| 12:1 | use-time, seconds, read-only | Do not confuse with filter hours4:5 |
| 13:5 /13:7 /13:9 | AQI state / sampling state / AQI heartbeat | Add diagnostics before inferring reset causality |
| 15:5 /15:6 | filter-door bool / reboot-cause enum | Capture polarity and observed reboot causes |
| 15:8 /15:9 | hardware version / I²C error count | Useful board/sensor diagnostics |
| 15:10 | manual-level1–3, read-only | Do not enable writes merely because an external selector does |

These values come from the pinned schema snapshots and
[mb3 configuration](https://github.com/dhewg/esphome-miot/blob/adbd3bf948447651d66a82eab0807ea192ca858d/config/zhimi.airpurifier.mb3.yaml).
The schema's mode3 description is `None`; the earlier author's notes associate it
with presets. Retain both facts instead of declaring a universal UI label.

Specific conflicts:

1. **15:10 access:** all three schemas say read-only; YAML exposes a writable select.
   Use 2:4 for the documented writable level control until 15:10 writes are validated.
2. **Filter reset4:1:** schemas have empty input/output lists; YAML sends `3 0`.
   Do not enable the extra arguments as if they were part of the verified contract.
3. **Fan paths differ:** jaromeyer uses Favorite mode2 and index10:10; dhewg uses
   motor-favorite10:7, with its empty preset configured as mode3 for manual speed.
   Compare [modern fan writes](https://github.com/dhewg/esphome-miot/blob/adbd3bf948447651d66a82eab0807ea192ca858d/components/miot/fan/miot_fan.cpp#L137-L144)
   against actual readbacks before choosing a Matter speed mapping.
4. **Fault labels:** the translated model website disagrees on fault4/5 versus raw
   instance metadata/YAML. Retain `error_hum` and `error_temp` from the raw snapshots
   until hardware evidence confirms the association.

### Events and front-panel behavior

Published events are service8/event1 `child-lock-trigger`, service9/event1 `filter-eof`,
service9/event2 `filter-door-opened`, and service15/event1 `status_report` carrying
property1. The first three have no arguments in the schema. Service8/property1 is
`button-pressed`, a read-only string. **Property8:1 and event8:1 are different
namespaces.** Actions8:1/8:2 are toggle/toggle-mode; action4:1 resets filter life.

These are now named test candidates, not unidentified numeric events. Captures still
need to show which notifications are emitted, timing, button string values and
filter-door polarity. Do not infer a fault-clear action from an event definition.

### Practical hardware evidence and bringup configuration

- [jaromeyer issue10](https://github.com/jaromeyer/mipurifier-esphome/issues/10)
  reports a working 3H AC-M6-SC / AC-M6-B01 Rev3-XR and additional working units.
- [dhewg PR20 confirmation](https://github.com/dhewg/esphome-miot/pull/20#issuecomment-2081167227)
  reports successful mb3 configuration testing.
- [dhewg issue18](https://github.com/dhewg/esphome-miot/issues/18)
  reports working mb3 behavior despite no available time source. This supports a
  `time`→`0` fallback for core operation, not every time-dependent feature.
- [dhewg issue104](https://github.com/dhewg/esphome-miot/issues/104)
  discusses Rev3-BDR versus Rev3-XR programming/power differences; it does not show
  that their UART grammar differs.

Both configurations explicitly select **unicore** and ignore custom eFuse MAC/CRC
problems. These are concrete ESP32 bringup considerations missing from our placeholder
sdkconfig, not evidence that this particular device has a specific eFuse value.
See [modern options](https://github.com/dhewg/esphome-miot/blob/adbd3bf948447651d66a82eab0807ea192ca858d/config/zhimi.airpurifier.mb3.yaml#L14-L22)
and [earlier options](https://github.com/jaromeyer/mipurifier-esphome/blob/b319976282e794e2378f57ed013efb6e7c3bd75f/mipurifier.yaml#L7-L16).
A firmware's UART `mac` reply, Wi-Fi MAC selection and Matter persisted identity must
remain coherent. Nothing in this research writes eFuses or changes device identity.

### Generic protocol reference: useful but version-sensitive

[dhewg's linked serial reference](https://github.com/blakadder/miot/blob/d4118e1ab6f2a7b23f0f613a6f5a3019ef1289c3/README.md)
is a community translation of Xiaomi developer documentation, not independently
verified current official text. It supports the 4-second RPC deadline, CR framing,
64 arguments, model/version exchange and `MIIO_mcu_version_req`.

It recommends MCU polling around 200 ms (100–200ms range) and a 512-byte message limit.
These are sensible initial compatibility limits for the adapter; our dump's 900-byte
RX allocation is not evidence that the STM32 accepts equally large replies.
The translated reboot/restore timing is 0.5 seconds, while our image schedules 4 seconds:
retain the dump-specific timing rather than overwriting it with a generic document.

## Decision for the next development pass

A bounded mb3 ASCII transport prototype can now be implemented without guessing most
of the property schema. Start with separately typed read/write/action replies,
local telemetry/event acceptance, explicit transaction state, ≤512-byte lines,
configurable 13:9 compatibility heartbeat and observable diagnostic readbacks.
Use the existing Favorite-index path as a candidate, not an assertion that it is
equivalent to the modern RPM-like path. Keep conflicting writes/filter reset disabled.

Remaining qualification should target real unknowns: our MCU revision and boot trace,
heartbeat loss/sampling effect, command/readback timing and late responses, mode3
behavior, door/fault polarity, reset/commissioning policy, single-core/MAC behavior,
and actual Matter image size/OTA persistence. These do not invalidate the external
working-device evidence; they bound the claim we can make about our own replacement.
