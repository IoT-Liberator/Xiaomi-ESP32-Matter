# Hardware qualification checklist

On 2026-12-11 the image ran on two real 3H units: Matter commissioning with Apple Home, the Xiaomi cloud, MIIO LAN, the boot health confirmation, ESP32 updates over the LAN and from the stock firmware, STM32 updates through the stock bootloader and the return to the stock firmware worked. The items below are not recorded one by one. Preserve the4MiB stock dump and original manufacturing data before separately authorizing any hardware write. The image is installed as an application into the manufacturer's partition layout; the table and the bootloader stay.

- Restore/backup: verify stock SHA256, readable backup, actual flash size/revision/MAC and a recoverable programming path. Never change eFuses to satisfy a build setting.
- UART: confirm115200 8N1, TX17/RX16 on this board, model mb3, MCU metadata, heartbeat and bounded GET responses. Verify no startup motor/default-state writes.
- Controls: On/Off/Toggle; speed0 and1–15; PercentSetting boundary quantization; Auto/Sleep/Favorite/Preset; physical controls reflected back. Verify rejected/busy commands do not produce false MCU state confirmation.
- Measurements: PM2.5 µg/m³, temperature0.01°C, humidity0.01%, filter/RPM/vendor faults. Verify180-second expiry, nullable sensor reporting and unavailable FanControl Current attributes in each controller.
- Commissioning: read the unit's onboarding payload, provision Wi-Fi, add/remove fabrics, reconnect after power loss, administrator-opened commissioning window. Missing factory credentials must not enable an example PIN.
- OTA: run [OTA procedure](OTA.md), including signature corruption rejection, interrupted transfers, an update with an unsynchronised clock (it must proceed) and the return to the previous slot on failed UART startup/readback. Verify fabric retention and the previous image's signing key continuity.
- Endurance: repeated controls within UART rate limit, queue saturation, split/oversize UART frames, lost polling, power cycles, memory usage during BLE commissioning and OTA. Verify STM32 interlocks are still authoritative.

Keep115200-baud UART captures, Matter controller transcripts, exact image hashes, heap/stack measurements and power-interruption observations with the test record. A native build or parser simulation does not close these checks.

## 0.3.0 feature and calibration campaign (not executed)

Run only after explicit hardware-test authorization. Record firmware SHA, source manifest,
controller version, sensor calibration status, ambient conditions and raw timestamps for every run.

1. Confirm endpoint/cluster lists, Step boundaries (Off/1/15, both directions, wrap and LowestOff),
   all native modes and actual STM32 readback. Exercise Groups with provisioned group keys.
2. Exercise HEPA unknown/normal/warning/critical and all observed fault codes without bypassing
   the STM32 interlocks. Check sensor expiry and controller rendering of Failure/null/Unknown.
3. Bind a real PM sensor on the same fabric. Verify units, constant-value heartbeats for more than
   90 seconds, null/error recovery, unavailability, binding replacement/removal, fabric removal,
   subscription reconnection and confirmed native-Auto fallback. Reject fallback writes and verify
   the bounded retry/blocked indication; a successful enqueue is not a successful mode change.
4. Set UTC plus explicit timezone/DST tables. Test boot/recovery minute skipping, forward/backward
   time adjustments, repeated DST minutes, same-minute busy UART retries and slot precedence.
   Press physical Off within five seconds of scheduled On and confirm manual hold remains active.
5. Measure steady state at Off and each of the 15 Favorite steps. Record command step, raw RPM,
   estimated percent, true-RMS wall power and integrated energy with a calibrated reference meter.
   Repeat ascending/descending runs and at several filter-loading conditions. Include startup,
   coast-down and standby; quantify fit residuals instead of treating the current linear model as fact.
6. Measure acoustics at a fixed documented distance, orientation, room/background level and meter
   weighting/time setting. Store measured dBA separately from NoiseIndex. Only derive an acoustic
   calibration curve when signal-to-background and repeatability support it; do not label the
   existing relative index as dB.
7. Check coverage milliseconds and EEM timestamps while removing/restoring telemetry; reboot
   should reset session totals. Confirm `Measured=false`, absent fabricated voltage/current and
   persistence of configured coefficients/rules.
8. Stress BLE commissioning, multiple subscriptions and OTA simultaneously; record minimum free
   heap/largest block and task stack margins. Verify signed OTA apply and local readback rollback.

Suggested result columns: UTC/monotonic timestamp, firmware SHA, mode, requested step,
confirmed Favorite, RPM, PM2.5, ambient temperature/RH, model coefficients, estimated mW,
reference W/Wh, NoiseIndex, measured dBA, background dBA, test geometry, filter condition,
settling interval, repeat number and notes.

## 0.4.0 lifecycle/recovery additions (not executed)

- Capture both physical two-button gestures (five and fifteen seconds) with a stock MCU and
  confirm that each emits `restore`. This test deliberately changes device state: after `ok` and
  about four seconds, fabrics, Wi-Fi, schedules and the Xiaomi account binding are gone, the
  old LAN token is refused and a new one is in the journal and the enrollment record (read
  both by cable), the factory record, DID, MAC, region and calibration are intact, and the unit
  opens its commissioning window at the next start and takes the Matter code noted before. Check that a second gesture within
  30 seconds, a gesture during an OTA or MCU update, and a gesture while a new image is on trial
  do not reset.
- Read the LAN token with ArmLanToken/ReadLanToken from chip-tool after a factory reset and
  recommissioning: the answer is the token the unit now accepts over MIIO LAN; a read without an
  arm, after 30 seconds, from another node or fabric, without a timed invoke, or a second read on
  one arm is refused; nothing of the token appears in the unit's log.
- Confirm bare reboot waits approximately four seconds after ACK with no outstanding/new RPC.
  Test failed ACK, malformed lifecycle arguments and commands during candidate validation/OTA.
- Verify custom factory reset rejects PASE, groups, non-administrators, another node/fabric,
  expired arm and non-timed confirmation. Record preserved factory identity/calibration and
  cleared fabrics/Wi-Fi/schedules. This test deliberately changes device state.
- Inject idle RX loss: old cache invalidated, SET/ACTION blocked until successful core GET.
  Inject active RX loss, partial TX and delayed responses: remain quarantined after ESP-only
  restart; never infer MCU reset from silence. Confirm an actual MCU reset independently before
  testing the administrative session-reset assertion.
- Exercise power loss, software reset, watchdog reset, RTC retention and NVS failure while
  healthy, in flight and quarantined. Confirm an old buffered line cannot cross a peer-reset
  boundary. No software-only fixture establishes the board's electrical reset relationship.
- Verify OTA still controls the purifier during download, pauses UART/heartbeat only at Apply,
  resumes on synchronous/asynchronous apply failure, and handles failed SDK work/timer dispatch
  through the bounded apply watchdog. Check the candidate's readback health and rollback.
- Test buzzer writes/expiry, network icon transitions and UART software-version output. Measure
  resident/minimum heap and largest block with NimBLE retained after commissioning. Use these
  results before admitting MIIO Cloud or a second provisioning protocol.

## PR #7 BLE dump capture check (unresolved, 2026-10-27)

The repository contains no stock UART capture confirming the `0.1.0` literal in
`ble_config dump`. Static evidence in [STOCK_UART_CONTRACT.md](STOCK_UART_CONTRACT.md)
identifies the formatter and its bracketed layout, but does not qualify that version
literal on the owner's stock firmware. The parser test preserves the current bytes;
it is not independent evidence of stock behavior. PR #7 delta-review item 9 therefore
remains partial for this subitem. Changing the literal without that evidence could
break the STM32 handshake, so the implementation is unchanged.

For a separately authorized stock-firmware capture, retain the complete timestamped
request/reply bytes for `ble_config set <product_id> <four-digit-version>` and
`ble_config dump`, including delimiters and line terminators. Record the stock image
hash, board/model and reported MCU version. Compare both the prefix and zero-padded
suffix against the fixture, and attach the sanitized capture with its provenance before
claiming this subitem fixed. Do not substitute a replacement-firmware transcript for a
stock capture. No device access or configuration change was performed for this follow-up.
