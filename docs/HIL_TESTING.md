# Hardware and controller checks

Use this guide to test a specific build on a specific appliance. The
[purifier feature list](MATTER_FEATURES.md) and [robot mapping](../robot/docs/RVC_MAPPING.md)
identify the controls implemented in firmware. A controller can hide a
supported attribute or command. Compare its UI with the endpoint's cluster
and command lists before diagnosing a firmware omission.

## Identify the test configuration

Record the product and board revision, ESP32 image version and hash, MCU
firmware, controller and OS versions, and whether the MCU is original or
replaced. For OTA record the initial and final application slots and versions.
Keep raw traces, backups, pairing codes, identifiers and credentials private.
Sanitized reports can include relative timestamps, command names, outcomes
and measured values.

- Check the [model and layout](PRODUCTS.md), backup scope and recovery
  path before a write. The [3H hardware guide](HARDWARE_EVIDENCE_3H.md)
  distinguishes ESP32 flash, readable eFuse data and separate MCU storage.
- Correlate MCU polls, UART acknowledgements, fresh telemetry and Matter
  reports by monotonic timestamp. A queue admission, a successful MCU
  reply and a physical state change are three different observations.
- Record whether a missing value is unsupported by the profile, unavailable
  from this MCU or sensor, expired, or present on Matter but absent from
  the controller UI.

## Commissioning and connectivity

1. Confirm the advertised product, endpoint list and per-device onboarding
   information. Commission through the intended controller, verify Wi-Fi
   recovery after a restart and confirm subscriptions resume.
2. Where supported, open a commissioning window from the controller and
   check the [panel behavior](MIIO_EXTENSIONS.md). Verify that the display
   clears on closure and that Identify leaves the fan setting unchanged.
3. Exercise the [Matter LAN command](MIIO_LAN_TOKEN_MATTER.md) with the
   existing administrator session. Check that the local integration still
   works after a restart, with no change to Wi-Fi or fabric membership.
   Verify that an unauthorized or untimed request fails. Keep response
   bytes out of recordings and logs.
4. Disconnect the network and check that local controls and telemetry
   acknowledgements continue. On reconnection compare the panel state,
   Matter reachability and Xiaomi Cloud status independently.

## Purifiers

| Check | Observation |
| --- | --- |
| Power and speed | Exercise Off, the first and last supported speeds, percentage boundaries and Step. Compare the commanded level with a later readback and measured RPM. Respect the profile's 12 or 15 levels. |
| Modes and panel | Exercise Auto, Sleep, Favorite and Preset where present. Smartmi omits Preset. Confirm that panel control reaches Matter and that a rejected command leaves the actual state visible. |
| Measurements | Compare PM2.5 in µg/m³, temperature in 0.01 °C and humidity in 0.01% with source readings. Check the 180 s freshness boundary and the controller's rendering of unavailable data. PM1.0 and PM10 are absent with an H43 sensor, and appear after one restart with an H42 or H44. |
| Filter and faults | Compare available filter condition and warnings with the MCU. Observe door and fault reporting with interlocks intact. Filter reset is absent from the Matter endpoint. |
| [Operating Profiles](OPERATING_PROFILES.md) | Discover EP1 server 0xFFF2FC01 outside safe mode. Check View readback, Manage invocation and refusal with View alone. Verify that a saved assignment survives restart and compare SelectedProfile and ActiveProfile with the MCU, including manual mode and power off. |
| [Cooperative Auto](COOPERATIVE_AUTO.md#validation-and-qualification) | Check the local climate and particulate attributes on endpoint 2. Bind a source, enable participation and check fresh and unchanged samples, loss and reconnection. In Auto, the MCU stays in Auto and uses local input when external observations expire. |
| Schedules | Check timezone and DST changes, repeated or skipped local minutes, competing rules and manual hold after a physical or Matter command. |

### Power, energy and noise

The power model is an estimate. Compare settled readings at Off and each
Favorite level against a calibrated wall meter. Record RPM, reported mW,
reference W and Wh, filter condition, settling time and direction of the
speed sweep. Include standby and coast-down. Check that energy coverage
excludes missing telemetry and that a restart begins a new session.

Record measured dBA separately from the relative noise index. For a useful
comparison include distance, orientation, background level, weighting and
time setting. A relative index alone provides no acoustic measurement.

## MJSTG1

Use the [robot's bench diagnostics](../robot/docs/BENCH_DIAGNOSTICS.md) and
[mode mapping](../robot/docs/RVC_MAPPING.md). Compare run and clean modes,
mop detection, charging and battery reports with actual state. For a
supervised movement test, observe start, pause, resume, return to dock and
completion. The robot endpoint exposes no room selection or map history.

## Updates and recovery

- For [ESP32 OTA](OTA.md), check exact model and version, transfer progress,
  restart, [boot health](BOOT_HEALTH.md), controller reachability and fabric
  retention. Keep normal signed OTA, a one-boot backup session and persistent
  return to stock firmware as separate test cases.
- A one-boot backup changes the inactive slot before the snapshot. Verify the
  returned data against the reported digests and confirm that the original
  application starts again. Retain any earlier factory image separately.
- A [3H STM32 update](MCU_UPDATE.md) has its own transfer and boot checks.
  The Elite, 4, 4 Pro and Smartmi MCU simulator files have no hardware
  installation path through these ESP32 builds. MJSTG1 has no MCU updater.
- Use the [simulators](VALIDATION.md) for interrupted transfers and delayed
  UART replies. Compare the observed recovery with the [timeout rules](MIOT_PROTOCOL.md#timeouts-and-link-recovery).
  RX loss, an expired SET and a latched transport fault have different outcomes.
- During combined BLE, subscriptions and updates record minimum free heap,
  largest free block and task stack margins. Correlate any restart with
  progress, the active slot and the next boot's readback.

**Factory reset removes the current setup.** On the stock 3H MCU, both
two-button holds send `restore`. Use [lifecycle and recovery](LIFECYCLE_RECOVERY.md)
to check what survives a reset. A reboot alone should retain configuration.
