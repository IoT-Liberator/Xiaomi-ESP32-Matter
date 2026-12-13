# Lifecycle and UART recovery — 0.4.0 development

These policies are implemented, host-tested and statically reviewed. They have not been
executed on the owner's purifier. MCU firmware updating and ambiguous filter-reset actions
remain disabled. No physical reset or flash was performed during implementation.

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
- Duplicate lifecycle admission is suppressed for 30 seconds. Failure to send the UART ACK
  cancels the reserved action. An ACK indicates admission; the later SDK action may fail.

**Which gesture sends `restore`.** The stock v17 MCU sends `restore` for both panel gestures:
holding both buttons for five seconds (pairing, in the stock firmware) and for fifteen seconds.
The ESP32 cannot tell them apart, so **with a stock MCU both gestures factory-reset this
firmware**, just as the stock ESP32 firmware erases its Wi-Fi on both. This project's MCU
firmware, with the MIIO extensions armed, sends the panel's commissioning request (`event_occured
91 1`) for the five-second gesture instead of `restore`: with it that gesture stays a pairing
gesture (a commissioning window, nothing erased). Its fifteen-second gesture sends `restore`, and
on plain MIIO it sends `restore` for both, as the stock MCU does. That mapping belongs to the MCU
firmware ([MIIO_EXTENSIONS.md](MIIO_EXTENSIONS.md), section 6) and is not changed here. Button property `8:1` and
event `8:1` are distinct namespaces; neither is taken to mean a reset. The gestures have not been
captured on this board.

**No suppression rule.** The stock firmware may answer `ok` to `restore` and do nothing: when its
local restore is disabled, it suppresses the restore while connected or during the first hour of
uptime ([STOCK_UART_CONTRACT.md](STOCK_UART_CONTRACT.md)). That rule is not taken over. Its switch
belongs to the Xiaomi Cloud, which this firmware does not follow, and a rule on uptime or
connection would refuse the reset in exactly the cases an owner needs it: a unit just powered up
to be reset, or one that is connected to a network the owner no longer controls. The guards are
the ones above: idle link, no update or maintenance in progress, no image on trial, at most one
reset per 30 seconds, and a verb that must arrive alone on its line.

NimBLE is retained after Matter commissioning (`USE_BLE_ONLY_FOR_COMMISSIONING` disabled), so
later physical commissioning can use BLE. This changes resident-memory behavior and requires
heap/stack measurement. It does not implement Xiaomi BLE provisioning.

## Authenticated administration

Development vendor cluster `0xFFF20000`, endpoint 1, accepts these custom command IDs with an
**empty TLV structure**. Each handler explicitly requires a fabric-authenticated CASE subject
with **Administer** access to the path; group and PASE invocations are rejected.

| ID | Command | Policy |
|---|---|---|
| 0 | OpenCommissioning | Fresh 300-second BLE/DNS-SD basic window |
| 1 | RestartESP | Deferred idle-transport ESP restart |
| 2 | ArmFactoryReset | Arm for 30 seconds, bound to the invoking fabric and node |
| 3 | ConfirmFactoryReset | Same administrator, unexpired arm and timed invoke required |
| 4 | ConfirmMCUReset | Explicit operator assertion that the STM32 was actually reset; clear old session and require fresh core readback |
| 5 | ArmLanToken | Arm for 30 seconds, bound to the invoking fabric and node; an arm of its own, separate from command 2 |
| 6 | ReadLanToken | Same administrator, unexpired arm and timed invoke required; one arm, one answer. Answered with LanTokenResponse (7): field 0, the current 16-byte LAN token (octet string). `UnsupportedAccess` when the arm or the session does not qualify, `NotFound` on a unit without a token. The token is never logged |

Commands 2/3 and 5/6 share one rule, a pure function host-tested in `tests/admin_arm_test.c`
(`main/admin_arm.c`): only a CASE administrator of a fabric arms; the confirmation is admitted
only for the same fabric and node, before 30 seconds have passed, as a timed invoke, and it spends
the arm; a later arm replaces an earlier one. Command 6 reveals a secret
([SECURITY_NOTES.md](SECURITY_NOTES.md)); it does not change anything.

Command 4 must never be invoked merely because the ESP32 rebooted, a quiet interval elapsed,
or an unrelated GET succeeded. The code cannot electrically verify an STM32 reset on the
currently unqualified board. Until a qualified peer-reset signal/sequence exists, the operator
owns that assertion; it is not an automatic resynchronization shortcut.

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
[STORAGE_MAP.md](STORAGE_MAP.md), "What a factory reset erases". The STM32, its filter counters and
its current motor state are not reset by this operation. A factory reset is not a way to discard
unresolved UART replies.

**Learning the new token.** Discovery never returns the token, every MIIO method needs it, and
the Cloud client is off after the reset. The owner reads it through Matter: commission the unit
again (its Matter code does not change, so a QR code or manual pairing code noted before the
reset works), then, as the same CASE administrator, invoke ArmLanToken (5) and within 30 seconds
ReadLanToken (6) as a timed invoke; the answer carries the token. With chip-tool from the pinned
SDK and the unit as node `0x1234`, within 30 seconds of each other and from the same controller:

```sh
chip-tool any command-by-id 0xFFF20000 5 '{}' 0x1234 1
chip-tool any command-by-id 0xFFF20000 6 '{}' 0x1234 1 --timedInteractionTimeoutMs 5000
```

The answer is LanTokenResponse (command `0x0000_0007` of cluster `0xFFF2_0000`); its field 0 holds
the 16 bytes of the token, to be written as 32 hexadecimal digits into the token file the MIIO
tools read. A second read needs a new arm. chip-tool prints the answer in its log, so that log now
holds the token: do not share it. The unit itself never logs the token.

## Recovery boundaries

| Failure | Behavior |
|---|---|
| Request expires before transmission | Expire that request; continue normal dispatch |
| Incomplete/malformed line, no transmitted ambiguity | Drop the frame/tail; continue parsing complete frames |
| RX loss, with or without an RPC outstanding | Cancel unsent work, clear cache, block SET/ACTION and require a successful core GET containing power and mode; an outstanding RPC stays pending and, unanswered, expires as below |
| Partial/failed TX, unstructured active error | Cancel work and quarantine dispatch; unsolicited telemetry and identity/time queries remain available |
| Independently confirmed MCU reset | Serialize RX flush/session reset with UART reading, clear quarantine and require fresh core readback before writes |

There is no transaction ID on this wire. A delayed response can match a future request with the
same shape; quiet time, repeated polls and ESP-only restart do not establish a new peer session.
Automatic recovery therefore deliberately covers only the non-ambiguous cases.

An RTC guard marks outgoing mutating `set_properties`/`action` RPCs (not read-only GET polls) and is cleared only after a matched completed/rejected reply.
Recognized ambiguity is also latched in NVS. An ESP software reset must not silently admit old
responses into a clean session. RTC retention, NVS error behavior and each real reset/power-loss
case still need device tests; software reset is not evidence of an MCU reset.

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

The normal Wi-Fi/display mapping is now `unprov` without saved configuration, `offline` when
configured but disconnected, `local` when connected without a Matter fabric, and `cloud` when
connected with a Matter fabric. `cloud` remains a legacy UI compatibility token, not a claim
of an authenticated Xiaomi Cloud session; the experimental OTS client reports its own state. UART `version` reports the built application version.

## New vendor attributes

All IDs are decimal, cluster `0xFFF20000`, endpoint 1.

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

Counters are per ESP boot. The extra telemetry poll now includes buzzer state and MCU reboot
cause `15:6`; the latter remains available in the typed cache for qualification/debugging.

## Release delivery

`tools/build-firmware.sh` passes source version defaults on every build, avoiding stale CMake
cache versions; explicit caller `-D` overrides take precedence. It exports an exact source
manifest and rejects source changes during the build.

The tag release workflow now builds, tests, signs and verifies its own artifacts before
publication. Tag must match `PROJECT_VER`; numeric OTA identity and prior stable release ordering are
enforced by the [release version policy](OTA.md#release-version-policy-041-onward). Configure
the `firmware-release` GitHub environment and its retained `OTA_SIGNING_KEY_PEM` secret before
running it; configure environment protection according to the repository's release policy.
Missing key fails the job. There is no ephemeral-key fallback for releases. No credential was
uploaded, tag pushed, release published or remote workflow executed in this implementation run.
