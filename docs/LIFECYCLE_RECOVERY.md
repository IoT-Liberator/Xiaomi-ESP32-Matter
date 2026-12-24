# Commissioning, reset and UART recovery

## Before pressing both 3H buttons

| 3H controller | Hold both buttons for five seconds | Hold for fifteen seconds |
| --- | --- | --- |
| Original v17 or project MCU using plain MIIO | **Factory reset** | **Factory reset** |
| Project MCU with service 91 active | Open a commissioning window | **Factory reset** |

A stock MCU sends the same `restore` line for both gestures. The ESP32 cannot distinguish them. With [service 91](MIIO_EXTENSIONS.md) active, the five-second gesture sends `event_occured 91 1` instead. For other models check the controller's mapping before using a gesture. A [factory reset](#what-a-factory-reset-erases-and-keeps) removes saved networks and fabrics.

For commissioning use the appliance’s own QR code or manual code. A compatible 3H controller can [show the code on the panel](DIAG_JOURNAL.md#the-pairing-code-on-the-panel). An existing Matter administrator can open a basic window without erasing any fabric. With Wi-Fi and a fabric saved, the appliance boots without Bluetooth and uses the IP network. See [Bluetooth LE lifetime](SERVICE_LIFECYCLE.md#bluetooth-le-lifetime). [Xiaomi BLE setup](XIAOMI_BLE.md) and [MJSTG1 hotspot setup](../robot/docs/SOFTAP.md) are separate from Matter commissioning.

## Physical/stock UART commands

- Bare `restore`: a **factory reset** of this firmware, the same operation as the authenticated
  vendor command below ("What a factory reset erases and keeps"). Admitted like `reboot`: only
  with idle UART (no request awaiting its result, none queued), no maintenance lease (Matter OTA,
  Xiaomi OTA, MCU update) and no other lifecycle action; then reserve, transmit `ok`, commit.
  RPCs and heartbeat are paused, and the reset runs on the Matter task 4000 ms after the `ok`.
  A failed `ok` cancels the reservation. A second `restore` within 30 seconds is refused.
  While a newly installed image is on trial and the unit may still return to the other slot
  (`boot_health_may_return()`), the reset is not carried out and the lifecycle result is
  "failed"; the `ok` has then already been sent, as with the stock firmware an `ok` does not
  prove that a reset happened.
- Bare `reboot`: accept only with idle UART and no competing maintenance action, transmit `ok`,
  then restart ESP32 after 4000 ms. Pause new RPCs and heartbeat through the deferred restart.
  Preserve persistent settings and any unresolved UART ambiguity.
- `factory`: remains unsupported. In stock firmware this means manufacturing-network setup,
  not ordinary factory reset. `update_me` also remains unsupported without qualified MCU-update
  semantics. Extra arguments are rejected instead of silently interpreted.
- Duplicate lifecycle admission is suppressed for 30 seconds. A pairing
  request does not hold back a factory reset. Failure to send the UART ACK
  cancels the reserved action. An ACK indicates admission; the later SDK action may fail.

The purifier responds to a valid `restore` independently of uptime and Cloud connection. The button property and button event with ID `8:1` do not initiate a reset.

## Authenticated administration

On endpoint 1, cluster `0xFFF2FC00` checks the CASE session and **Administer** privilege for the requested command. The request carries an empty TLV structure. Group and PASE sessions do not qualify. Only command 8 is shared with the robot.

| ID | Purifier command | Effect |
| --- | --- | --- |
| 0 | Commission | Open a basic window for 300 seconds using the available transports. |
| 1 | Restart | Restart the ESP32 once the transport is idle. |
| 2, 3 | ArmReset, FactoryReset | Confirm the factory reset with a timed request from the same fabric and node within 30 seconds. |
| 4 | ConfirmPeerReset | Confirm an independently observed MCU reset. Clear the old session and require fresh power and mode readback. |
| 5, 6 | ArmLanToken, ReadLanToken | Legacy read of the existing device credential. Requires its own arm and timed confirmation from the same administrator within 30 seconds. Response 7. |
| 8 | GetOrProvisionLanToken | Timed [LAN administration](MIIO_LAN_TOKEN_MATTER.md) on any of the six models. Response 9. |

The two arms are independent and single-use. See [the command handlers](../main/matter_lifecycle.cpp) and [arm tests](../tests/admin_arm_test.c). An ESP32 restart, quiet UART or unrelated GET cannot confirm an MCU reset. The ESP32 has no electrical confirmation of that reset.

### What a factory reset erases and keeps

One operation, reached by the stock MCU's `restore` or by the vendor command 3 above. It erases
the Matter fabrics and Matter configuration (`InitiateFactoryReset()` of the pinned SDK), the saved
Wi-Fi, the application's schedules and air policy, and what the owner bound: the Xiaomi account,
the Cloud switch, the BLE registration and the time offset. It **replaces the LAN token** with a
new one from the hardware random number generator, in the Wi-Fi journal and in the Xiaomi
enrollment record, so whoever held the old token has no access afterwards. It keeps the unit's
identity: the factory record (passcode, discriminator, so the Matter code is unchanged), the DID,
MAC and region of the Xiaomi enrollment record, the region in the journal, the boot health record, `ota_identity`, fan calibration in `purifier/model`, UART ambiguity in
`uart_guard`, the MCU image store, and `minvs`, which is never written. Details and locations:
[reset and persistent storage](STORAGE_MAP.md#what-a-matter-factory-reset-erases). The STM32, its filter counters and
its current motor state are not reset by this operation. A factory reset is not a way to discard
unresolved UART replies.

After a reset, use the existing pairing code to commission the unit again. The Cloud client starts disabled. A Matter administrator can then use [LAN administration](MIIO_LAN_TOKEN_MATTER.md). Store device credentials privately and exclude controller response logs from reports.

## Recovery boundaries

The [UART recovery table](MIOT_PROTOCOL.md) describes how an expired read, expired write, lost input or failed transmission affects the queue. An expired action has an unknown outcome and is never replayed automatically. The UART has no transaction ID. An ESP32-only reboot does not prove that the peer discarded a late response.

The purifier marks outgoing mutations in RTC state and persists recognized ambiguity in NVS. A session fault requires a confirmed peer reset and a fresh core read before further writes. For the [robot](../robot/docs/MIOT_RPC.md) the core read is status `2:1`.

## OTA and concurrency

UART reads and parser feeds share the same mutex as explicit peer-session reset. Lifecycle
callbacks only reserve/commit a bounded state; actions execute later outside that mutex.
An execution lease lasts through commissioning/reset dispatch, not merely until its queue item
is consumed. Candidate-boot maintenance exclusion is installed before the UART task starts.

OTA download holds maintenance exclusion while ordinary UART control continues. At Apply,
retry idle admission once per second up to 15 times; then atomically pause RPCs and heartbeat
through the SDK's asynchronous reboot. Cancellation or failure releases the owned pause.
`kOtaApplyFailed` is handled explicitly. Idle-terminated downloads also cancel pending
application actions and release the owned lease on a later CHIP turn, after queued BDX abort
cleanup; `UpdateCancelled()` is not required for that path. A 20-second watchdog cancels an unapplied update, or
finishes the intended ESP restart if the boot partition was selected but the SDK restart did
not occur. Neither path resumes UART in the middle of an intended OTA reboot.

The normal Wi-Fi/display mapping is `unprov` without saved configuration, `offline` when
configured but disconnected, `local` when connected without a Matter fabric, and `cloud` when
connected with a Matter fabric. `cloud` remains a legacy UI compatibility token, not a claim
of an authenticated Xiaomi Cloud session; the experimental OTS client reports its own state. UART `version` reports the built application version.

## Purifier diagnostics

All IDs are decimal, cluster `0xFFF2FC00`, endpoint 1.

| ID | Type | Meaning |
|---|---|---|
| 25 | nullable bool RW | Buzzer enable (`5:1`), with readback/expiry; null writes rejected |
| 26 | u32 RO | UART state: 0 ready, 1 awaiting core readback, 2 quarantined |
| 27 | u32 RO | Fault: 0 none, 1 transmitted timeout, 2 TX, 3 active RX loss, 4 remote error, 5 retained ambiguity |
| 28 | u32 RO | Expired requests, including unsent queue expiry |
| 29 | u32 RO | Rejected completed requests |
| 30 | u32 RO | RX loss/error count |
| 31 | u32 RO | Successful recovery readbacks |
| 32 | u32 RO | Malformed line count |
| 33 | u32 RO | Age of last successful GET in ms; UINT32_MAX means none |
| 34 | u32 RO | Denied/unsupported lifecycle commands |
| 35 | u8 RO | Last lifecycle result: 0 none, 1 pending, 2 completed/admitted to SDK, 3 failed |

Counters restart with the ESP32. The extra telemetry poll includes buzzer state and MCU reboot cause `15:6`. See [all vendor attributes](MATTER_FEATURES.md#development-vendor-attributes) and [trial boot and fallback](BOOT_HEALTH.md).
