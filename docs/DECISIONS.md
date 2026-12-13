# Decision journal

Decisions of the owner that shape the ESP32 firmware, newest first: what was decided, what it
removed and what stands in its place. The pages linked from an entry describe the present state;
this page is the only place that says what was given up. The STM32 firmware stands as
[rust-rewrite/PROGRESS.md](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/PROGRESS.md) describes.

## 2026-12-11: the vendor's Bluetooth LE side in the 3H image, its log at ERROR

**Decision** (the owner's). The 3H image is built with `CONFIG_XIAOMI_BLE`
(`tools/product_catalog.py`; [XIAOMI_BLE.md](XIAOMI_BLE.md)), for parity with the stock firmware.
Its log stays at ERROR for the unit and ESP-IDF, connectedhomeip prints none: the warnings-level
image with it is about 7.9 KB larger than the slot. Measured on 0.7.2 with the Wind feature, PM1,
PM10 and Identify: 1,440,789 bytes, 1,003 bytes left in the stock slot of 1,441,792; static DRAM
117,972 of 124,580 bytes. Any further code needs room taken elsewhere first.

| Decision | Rejected |
|---|---|
| The vendor's Bluetooth LE side on, the log at ERROR | The warnings-level log without it (the image of 2026-12-10); the option off until room is made |

## 2026-12-09: Bluetooth LE for Matter's windows on a unit without a fabric

**Decision** (the owner's). A unit with a network and no Matter fabric (Xiaomi-only, or set up
and never commissioned) keeps its Bluetooth LE memory reserved, about 45 KB less heap, and Matter's
commissioning windows advertise over Bluetooth LE as well as on the network. A unit with a fabric
keeps the earlier behaviour: Bluetooth LE never started, its memory in the heap. After its first
commissioning, a unit started without a fabric stops Bluetooth LE and gives the memory back.
The NimBLE host runs idle between windows: the SDK's BLE manager cannot start it twice in one
start ([SERVICE_LIFECYCLE.md](SERVICE_LIFECYCLE.md), step 2).

| Decision | Rejected |
|---|---|
| Bluetooth LE for windows on a unit without a fabric | Adding such a unit to Matter on the network only (the step-2 behaviour of 2026-12-07) |

## 2026-12-09: the Matter OTA needs no valid clock

**Decision** (the owner's). The requestor no longer cancels an update while the wall clock is not
valid; signature, identity and version are checked as before ([OTA.md](OTA.md)).

| Decision | Rejected |
|---|---|
| An update with an unsynchronised clock goes through the same checks | The earlier valid-clock gate, which no check of the update read |

## 2026-12-09: MIIO extensions on service 91 replace the binary link to the MCU

**Decision** (the owner's). The ESP32 drops the earlier binary link to the MCU. What existed only
on that link is carried by MIIO extensions, service 91 of the MCU's MIIO spec
([MIIO_EXTENSIONS.md](MIIO_EXTENSIONS.md), the contract with the STM32 firmware). The work done on
the binary link, and the frame CRC it had, are given up knowingly.

| Decision | Rejected |
|---|---|
| Every MCU is on MIIO. The ESP32 reads 91:1 after each `model` line; a version arms the extensions, an error leaves plain MIIO. Old and new firmware on either side keep working on plain MIIO | Keeping the binary link beside the extensions: two links to keep in step for nothing MIIO cannot carry |
| The curves (91:30-91:33), the pairing code (91:20), the panel's commissioning request (event 91 1), and the MCU's information (91:2-91:13) go over MIIO. PM1, PM10, the sensor serial and the fault mask are read and kept, with no new Matter cluster | New Matter attributes for them |
| An MCU update always goes `down update_fw` and XMODEM to the stock bootloader; afterwards 91:4 and 91:5 are compared with the image sent ([MCU_UPDATE.md](MCU_UPDATE.md)) | A hand-over protocol of our own before the bootloader |
| The way back to the stock firmware goes like any `update_fw` push: no EEPROM check before it; `without_backup` accepted, not required for it (the EEPROM gates were lifted on 2026-12-05) | Keeping the `Nv` comparison over MIIO |
| A program action may leave up to 4 s after its minute (the MIIO queue's expiry) | Dropping a queued request unsent at the end of the minute |

What it changes: the binary link's component, link switch, tools and tests are gone; the option
is `CONFIG_MCU_MIIO_EXT` in `main/Kconfig`. The MCU's PM2.5 arrives over MIIO 3:6: up to 1000 for
Matter while the MCU is armed, 0 to 600 otherwise, and never above 600 toward Xiaomi's LAN and
Cloud clients (the stock spec's range).

## 2026-12-08: an update on a unit with no network is confirmed on working alone

**Decision** (the owner's). A trial judges reachability only on a unit that has a network
configured. With none, an update of this firmware is confirmed as soon as it works
([BOOT_HEALTH.md](BOOT_HEALTH.md)). Narrowed the same day: as first written it applied to every
image, and a first installation over the stock firmware whose import of the stock settings finds
nothing would then keep an image with no network, no LAN identity and no way to read its Matter
code, where the earlier rule gave the unit back to the stock firmware after three starts. That
case keeps the earlier rule.

| Question | Decided | Why |
|---|---|---|
| An update of this firmware on a unit with no network | Confirmed when it works | The earlier rule gave it three starts of 60 s and then the other slot: it held the owner to setting the unit up within minutes, and set-up is refused during a trial. Found on a development board: after a factory reset on a trial image the unit restarted every minute and could not be added |
| What it gives up | The way back from an update that works and would fail only once a network is given | Without a network no image is reachable; the confirmed image in the other slot is not either until set up. An image whose Wi-Fi fails is still reachable over BLE for set-up and over the cable |
| A first installation, or any other image, with no network | Unchanged: three starts of 60 s, then the other slot | Nobody could reach or commission it; the stock firmware behind it can still be set up |
| A unit with a network | Unchanged: 300 s per start, three starts | There the trial checks that an update did not take the owner's access away |

## 2026-12-08: a panic restarts the unit silently

**Decision.** `CONFIG_ESP_SYSTEM_PANIC_SILENT_REBOOT` replaces the panic report: a crash, a failed
assertion or check restarts the unit without printing the register dump and backtrace on UART0.
It frees 1,928 bytes of the 3H image and keeps the image with `CONFIG_XIAOMI_BLE`, which had
gone 228 bytes past its slot, inside it with 1,791 bytes left ([SIZE_BUDGET.md](SIZE_BUDGET.md),
"Silent panic").

**What it removes.** The only crash evidence a unit gave on its console. A crash is still seen
remotely through `BootReason` and `RebootCount` of General Diagnostics, and boot health still
counts the restart; finding where it crashed now needs a build with the report and the crash
reproduced. It had been measured and rejected for that reason while the image had room.

## 2026-12-07: occurrences are sent as the stock firmware sends them

**Decision** (issue #21). The `event_occured` message now carries the stock firmware's members
beside `params`: `retry`, `timestamp` and `tick`. An occurrence is sent again until it is
acknowledged or 30 min old, as the stock firmware does, in place of three attempts within 60 s.
It replaces two rows of "what is reported to the Cloud" (2026-11-29): the 60 s lifetime was
chosen because a late notification had no time to tell its age, and the message now has one;
the three attempts were chosen against an occurrence refused for good, which the stock firmware
sends for its whole 30 min as well. The queue stays at 4 occurrences (stock: 16) to keep its
448 bytes of heap. Host-tested only ([XIAOMI_CLOUD.md](XIAOMI_CLOUD.md), "Reports and events").

## 2026-12-07: no remote UDP path to the Cloud

**Decision** (issue #22). The firmware reaches the Xiaomi Cloud by TLS only. The stock firmware's
remote UDP ("OTU") host mode is in its library and is never switched on by the stock image, so
no deployed unit is known to depend on it, and carrying it would mean a second login, a second
keepalive and the factory key on a second path ([XIAOMI_CLOUD.md](XIAOMI_CLOUD.md), "Remote UDP
(OTU)"). Not chosen: the UDP path as a fallback when TLS fails; the stock client does not fall
back to it either, it resolves its host list again.

## 2026-12-06: the 3H has one image

The image for this project's MCU firmware starts on MIIO and stays on plain MIIO whenever the MCU
does not speak this project's link, so it serves a 3H with the stock MCU firmware as the MIIO-only image did, and it is the image
that installs this project's MCU firmware. The owner dropped the MIIO-only image for the 3H; an
image with MIIO only stays meaningful for other devices whose MCU keeps its firmware.

| Decision | Rejected |
|---|---|
| `tools/build-firmware.sh` builds the mb3 image unless `MCU_MODEL` names another model; CI builds, checks and publishes that image only, with the Bluetooth LE variant built from it; a release builds it with the retained MCU key (`MCU_SIGNING_PUBKEY_PEM`) | Two images for the 3H: twice the CI time, and the smaller image's extra margin served no unit |

What it changes: every 3H unit carries the MCU updater and the Auto curve endpoints, and its flash
budget is that image's ([SIZE_BUDGET.md](SIZE_BUDGET.md)). PM2.5 is reported
up to 1000 on every unit. The MIIO-only build path stays in the sources for models whose MCU
keeps the stock firmware (`tools/product_catalog.py`); no such image is a deliverable.

## 2026-12-05: the 3H image prints no connectedhomeip log lines

The image with the Auto curve endpoints 6 to 12 was about 2 KB over the stock application
slot, about 6.5 KB with their safe mode, and the slices still to come add more. The owner first
chose to take the ten unused curves and the client session tickets out of mbedTLS (-7,584 bytes,
5,555 left with the endpoints, 1,579 with their safe mode), then replaced it with the error lines
of connectedhomeip ([SIZE_BUDGET.md](SIZE_BUDGET.md), "Profile endpoints in the 3H image").

| Decision | Rejected |
|---|---|
| The image with the endpoints compiles no log line of connectedhomeip (`CHIP_LOG_DEFAULT_LEVEL_NONE`): -43,872 bytes, 41,843 left with the endpoints | The curves and session tickets of mbedTLS: not enough for the slices to come, and they change the Cloud client's handshake. EP8 and EP9 without Scenes Management: their device type requires it |

What it changes: a failure inside the Matter stack of a 3H unit no longer prints its error
code on UART0. UART0 is read only with a cable on an opened unit, which no failure mode may
require; the remote signs (General Diagnostics, the vendor cluster) are unchanged, and the
application's and ESP-IDF's error lines stay. The default image is unchanged.

## 2026-12-03: a Matter administrator can read the LAN token

**Decision.** The LAN token is given to a Matter administrator who asks for it: vendor commands
ArmLanToken (5) and ReadLanToken (6), answered with LanTokenResponse (7)
([LIFECYCLE_RECOVERY.md](LIFECYCLE_RECOVERY.md)). It is how an owner learns the token a factory
reset drew; nothing else discloses it.

| Choice | Figures | Not chosen, in one line |
|---|---|---|
| CASE session with Administer on the path, an arm by the same fabric and node, a timed invoke | arm valid 30 s; one arm, one answer; the factory reset's own arm stays separate | Operate privilege: anyone who may run the fan would get the MIIO side. No arm: one mistaken invoke would print the secret |
| The answer is the token itself, 16 bytes, field 0 | | A derived or one-time code: the MIIO tools need the token |
| Disclosure in the MIIO discovery reply while the unit is unbound | | Not reachable: the reset erases Wi-Fi, and the only way back on the network, Matter commissioning, adds a fabric at the same time. And anyone on the LAN would see it |
| A Matter controller fetches it, chip-tool for example | | A LAN path to the token: it would open the secret to the holder of the old one |
| The arm rule is one pure function for both arms | `main/admin_arm.c`, host-tested | Two copies of the rule in the C++ glue |

**What it leaves open.** Not run with a controller: the exact form in which chip-tool prints the
answer is to be confirmed on a unit.

## 2026-12-03: `restore` from a stock MCU is a factory reset

**Decision.** The MIIO `restore` line that the stock v17 MCU sends is a factory reset of this
firmware, including the removal of all Matter fabrics. The stock MCU sends it for both two-button
gestures, five and fifteen seconds, so with a stock MCU both gestures factory-reset the ESP32,
as the stock ESP32 firmware erases its Wi-Fi on both. With this project's MCU firmware and the
MIIO extensions armed, the five-second gesture stays a pairing gesture (the panel's commissioning
request, [MIIO_EXTENSIONS.md](MIIO_EXTENSIONS.md)). The reset is the one the vendor command
already performed, extended to what the owner bound to the Xiaomi side. A factory reset erases the
LAN token and draws a new one; otherwise it is not a factory reset
([LIFECYCLE_RECOVERY.md](LIFECYCLE_RECOVERY.md), [STORAGE_MAP.md](STORAGE_MAP.md)).

| Choice | Figures | Not chosen, in one line |
|---|---|---|
| `restore` is admitted like `reboot`: reserve, `ok`, commit; idle link, no maintenance lease, no other lifecycle action | reset 4000 ms after the `ok`, RPCs and heartbeat paused; a second `restore` within 30 s refused | Keeping the 250 ms of a window: a reset must not cut a request in flight |
| Erased: Matter fabrics and configuration, Wi-Fi, schedules and air policy, and in the journal the Xiaomi account id, Cloud switch, BLE registration and time offset | | Keeping the account binding: a reset unit would still report to the previous owner's account |
| A new LAN token from the hardware RNG, in the enrollment record (written and read back, account id and Cloud switch removed) and then in the journal | 16 bytes, never all zero, all 0xff or the old token; at most 4 draws, else restart with nothing written | Keeping the token: whoever held it keeps control of the unit after its reset. Superseding only the journal: a start without a journal would import the old token again |
| Kept: factory record (Matter code), DID, MAC and region of the enrollment record, region and radio country in the journal, the boot health record, `ota_identity`, calibration, `uart_guard`, MCU images; `minvs` never written | | |
| No reset while a new image is on trial and the unit may return to the other slot | the `ok` is already sent; the lifecycle result is "failed" | Resetting anyway: the other image may have to read the journal the reset writes |
| No uptime or connection rule | | The stock rule (suppressed while connected or in the first hour when local restore is disabled): its switch belongs to the Xiaomi Cloud, and it refuses the cases an owner needs |
| No confirmation by cable or app | | |

**What it replaces.** `restore` opened a fresh 300-second commissioning window and erased
nothing; a factory reset kept the Xiaomi account binding in the journal.

**What it leaves open.** The gestures have not been captured on a unit; the reset has run on the host
only.

## Open: restoring the EEPROM on the way back

**Asked of the owner** (issue #38). The ESP32 stores and verifies a backup of the MCU's EEPROM
(FT24C64A, 8192 bytes) beside the stock backup, and nothing writes it back. This entry records
why nothing needs to yet, what the ways of restoring it would cost, and a recommendation; no
choice below is made.

**Superseded in part (2026-12-05, 2026-12-07).** The paragraph below describes the firmware
before the owner withdrew the backup-before-write gate on 2026-12-05: this project's MCU
firmware now writes the words v17's setters write, as v17 does (filter use, use time,
statistics, settings; [rust-rewrite/DRIVER_EEPROM.md](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/DRIVER_EEPROM.md)), and its
`Nv` reports the EEPROM as it is, not as it was at the start. The check of option A was made to
accept those words for that reason. Since 2026-12-09 the way back has no EEPROM check at all
(that entry): the check of option A went with the earlier binary link. The rest of this entry,
and the choice of B, stay open.

**What this project's MCU firmware did to the EEPROM until 2026-12-05: nothing.** The driver
(`mcu/crates/drivers/ee24`) has no write operation: its only bus transaction is a write of the
two address bytes followed by a read, the random read of the FT24C64A, and it forbids unsafe
code, so no other path to the bus exists in it. The one task that owns I2C1 calls that read and
the T/RH sensor at another address; the bootloader of this project has no I2C. The simulation
holds it: `sim/renode/tests/nv.robot` requires zero data writes on the EEPROM model across a
whole run, and the mutant that adds one (`mutant-nv-writes`) must be caught. The owner decided
on 2026-11-14 that the MCU's EEPROM query is read-only (WP-3.5b), and the stored version field stays at 17. An EEPROM left by the stock
firmware is therefore what the stock firmware finds again when it is restored, and an
image-only restore is complete.

**What changes that.** A write path in this project's firmware (settings, filter count,
`ResetFilter`; WP-2.4, safety tier S9). From then on the EEPROM may hold what the stock firmware
never wrote, and the way back must either restore the backup or prove the EEPROM is unchanged.
A backup is also not always newer than the EEPROM: one taken by hand before the stock firmware
ran on for months holds an older filter count, and restoring it would move that count back.

| Option | What it takes | Cost | Risk |
|---|---|---|---|
| A. Leave the EEPROM as it is; check, do not write (recommended now) | Implemented with issue #38 and removed on 2026-12-09: before the way back the ESP32 asked for the EEPROM's CRC-32C over a read-only query of the earlier binary link; since the review of 2026-12-07 a CRC other than the backup's is read out and compared word by word, and a difference only in the counters and settings the stock firmware's own setters write, in its ranges, goes on ([MCU_UPDATE.md](MCU_UPDATE.md)); any other difference, no backup or no answer refuses the way back (`result` 14) unless the request says `without_backup` | Done; no flash, no MCU change | A backup that is merely older than the EEPROM, or none, blocks the way back until the owner overrides |
| B. This project's MCU firmware writes the backup back, before handing the UART to the bootloader | New restore messages between the two firmwares, the EEPROM write path (S9, two independent reviews), the ESP32 sending 8192 bytes in reads it verifies, a typed confirmation | A change of the link contract, the S9 write path, its Renode model with write-cycle times, about one to two weeks | A power cut in the middle leaves an EEPROM neither image wrote; the stock firmware's reaction to one is not known. Needs the owner to revise the read-only decision of 2026-11-14 |
| C. The stock firmware restores it | A command of the v17 firmware that writes its EEPROM from outside | Not available: no such command is known in this repository's documents | |
| D. A bench restore over SWD or the EEPROM's own bus | A programmer at the unit | No firmware cost | Contradicts D7 (owners never use SWD); the casing must be opened |

**Recommendation.** A now, and B together with the first write path, never after it: the write
path must refuse until a backup is confirmed (it already must), and the
restore uses the same reviewed writer. At the same time the ESP32 should take its backup from
the MCU right after this project's firmware is installed, from the EEPROM the stock firmware left
(the host half of WP-3.5b), so that the backup is never older than the EEPROM the way back
returns to, and a difference then means a write. Owner to decide: B and its timing, and whether
the refusal on a difference (taken after a review of 2026-12-02, with the override) stays.

## 2026-12-03: four accepted security properties

**Decision** (issue #76). The owner accepts the following as properties of the unit with this
firmware. They are decided, not open findings.

| Accepted | What it means | What stands in its place |
|---|---|---|
| No Secure Boot and no flash encryption | The ESP32 starts what is in its flash without a hardware signature check, and the flash is readable by anyone with a cable to it. Enabling either would burn eFuses and replace the bootloader of the unit | The unit keeps the stock bootloader and the manufacturer's partition layout, and updates are installed in place on that layout ([OTA.md](OTA.md), [STORAGE_MAP.md](STORAGE_MAP.md)); downloaded application images are checked against this project's signing key before they are accepted ([SDK_INTEGRATION.md](SDK_INTEGRATION.md)) |
| The MCU may ask for a reboot or a commissioning window over the UART | Whoever controls the MCU, or the wires between it and the ESP32, can restart the ESP32 or open a commissioning window. Neither removes fabrics, Wi-Fi or settings | The ESP32 admits one such request at a time and suppresses repeats ([MIOT_PROTOCOL.md](MIOT_PROTOCOL.md), "Lifecycle and remaining boundaries") |
| The miIO hello reply exposes the device ID | Anyone on the LAN who sends a hello learns the unit's device ID, as with the stock firmware | Nothing else: the token, the onboarding values and `miIO.info` are only for requests made with the token ([MIIO_LAN.md](MIIO_LAN.md)) |
| The stock second-stage bootloader is kept | This project builds no bootloader that a unit runs, and its rollback is not relied on | The application's own boot health check ([BOOT_HEALTH.md](BOOT_HEALTH.md)) |

## 2026-12-02: MCU images are signed with ECDSA P-256

**Decision** (issue #37). The ESP32 offers this project's MCU firmware only when the image
carries a signature that verifies with a public key built into the ESP32 image; the digest named
by the LAN request remains, and the stock backup keeps that digest as its only trust
([MCU_UPDATE.md](MCU_UPDATE.md), "Who made the image"). This replaces, for this project's
firmware, the choice of 2026-11-29 not to check a signature on the unit.

| Choice | Figures | Not chosen, in one line |
|---|---|---|
| ECDSA over P-256 with SHA-256, verified by the PSA Crypto of ESP-IDF's mbedTLS | No new cryptographic code: P-256 and ECDSA verification are already linked, for the ESP32's own signed updates and for Matter | ed25519, as the link specification of the time and the issue first asked: the mbedTLS of ESP-IDF 5.5 has none, so it would be a vendored library or a component fetched for it. The candidates (a small C ed25519, the libsodium component) were not built and measured here, because fetching them was not part of this change; a library of a few KB of code is the expected order, against none |
| The signature block is in the reserved bytes of the stock slot header | 0x80 bytes at 0x008; the stock bootloader's CRC covers it and nothing reads it | A trailer after the image, which the stock bootloader would copy into the primary slot; a separate file, which could be lost from its image |
| The signature covers the kind, the version, the length, the key id and the SHA-256 of the image from its vector table | 0x40 bytes signed; bytes after the block must be 0xFF | Signing the whole image: the block cannot sign itself, and the CRC in front of it is a function of the rest |
| Checked at every verification of the slot from flash and before the download is stored | One P-256 verification per check; result 13 before anything is erased | Checking only at download: a later ESP32 image with another key would offer the old one |
| The public key is 65 bytes of constant data, generated by the build from a PEM file | Flash only, no static RAM | A key in NVS or the device record: anyone who can write either could replace it |
| CI draws a key in every run; a release uses one retained in the `firmware-release` environment | The private key is never in the repository, a build directory or a log | One key committed for development: it would end up trusted by an image somewhere |

**Cost.** In the image for this project's MCU firmware only: the verification code of the store, the 65 bytes of the
key and the table-free CRC-32C, all in flash, and no static RAM beyond a few fields of the
update's link object; the ECDSA and P-256 code was linked already. The default image contains
none of it. CI's figures against `main` for both images are in pull request #57.

**What it leaves open.** The time of one verification on the chip and its stack are not
measured on a unit. No release workflow signed an MCU image yet at the time, so the release key
did not exist. The MCU itself does not check the signature: its bootloader
is the stock one.

## 2026-12-01: one owner of Bluetooth LE advertising, behind an option that is off

**Decision.** Matter's commissioning advertisement and the vendor's FE95 advertisement share the
one advertising set of the chip through a coordinator that the linker places in front of the
NimBLE functions the Matter SDK calls; the vendor's service is registered beside Matter's with
explicit routing by connection (issues #14 and #15, [XIAOMI_BLE.md](XIAOMI_BLE.md)). All of it is
behind `CONFIG_XIAOMI_BLE`, which is off: the two images this repository delivers contain none
of it, and nothing changes for Matter. With the option on, the vendor's authentication is a
stub that refuses, the advertisement's field values are unset, and no phone application can
register. Nothing of this ran on a unit, with a phone or against the backend.

| Choice | Figures | Not chosen, in one line |
|---|---|---|
| Matter's five advertising calls and its service registration are redirected by the linker (`--wrap`), as the storage gate does for NVS | 6 functions; no SDK file changed; `tools/verify-firmware.py` requires all six wrappers in an image with the option and none without | A patch of the BLE manager: a third hash-pinned patch for a feature that is off. Asking Matter to stop and to advertise again through its public interface: it restarts Matter's 30 s fast phase at every change, and an application is told of a window only after it is open |
| Matter always has priority; the vendor's advertisement is sent only when the rule gives it the air | Never while a Matter connection exists or during Matter's fast phase (30 s); in the slow phase 700 ms of every 2,700 ms; alone when Matter does not advertise | Mutually exclusive windows chosen by the user: the purifier has no way to choose one. A combined advertisement: 31 bytes do not hold both, and a scan response would be a guess at what the phone application reads |
| The longest pause in Matter's advertising is the longest slow interval the Matter SDK allows itself | 1,200 ms (1,920 units of 0.625 ms): 500 ms of Matter's own interval and a vendor slice of 700 ms | A longer vendor slice, which would make the unit harder to find than any conforming Matter device may be |
| Matter's slice | 2,000 ms: four advertisements at 500 ms; 74 % of the cycle | Equal shares |
| The vendor's intervals | 100 ms in a slice (seven advertisements), 250 ms alone and unprovisioned, 1,000 ms alone and provisioned | The intervals of a stock unit: not known |
| A provisioned vendor side does not alternate | It advertises only while Matter does not | Alternating for a login nobody waits for during a Matter commissioning |
| Fast and slow are read from the parameters Matter asks for | at or below `CONFIG_BLE_FAST_ADVERTISING_INTERVAL_MAX` (40 units) | A 30 s clock of the coordinator's own, which could disagree with Matter's |
| A connection belongs to the advertisement it answered, for its whole life | The owner travels as the argument NimBLE keeps with the connection; table of 3 connections (`CONFIG_BT_NIMBLE_MAX_CONNECTIONS`), one of them the vendor's | Deciding by which attribute a phone touches first: a phone can touch both services |
| A connection reported right after the advertisement changed owner is nobody's until it touches an attribute | 100 ms after the change; closed after 15 s; Matter is told of it, with a connection event, before its first access to Matter's service | Trusting the owner NimBLE reports: it is the advertiser at the time the event is processed, not at the time the controller accepted the connection, and a commissioner would land in the vendor's session |
| Matter's characteristics are closed to a vendor connection by a guard in front of Matter's callbacks | A copy of Matter's service definition, at most 4 characteristics; Matter's attribute handles unchanged | Leaving them open: the SDK takes a write on its characteristic from any connection as the start of a Matter session |
| One vendor connection, closed when a commissioner connects, and after 15 s if nothing authorised it | 15 s is the vendor's public library's own authentication timeout | Keeping a vendor session beside a Matter connection |
| Writes are bounded at 20 bytes and copied to the stack; no heap in any callback | 20 = the payload of the smallest ATT packet and the length the profile declares; static state sized at build time ([SIZE_BUDGET.md](SIZE_BUDGET.md)) | A reassembly buffer: the framing is not known, so there is nothing to reassemble yet |
| The vendor's advertisement uses the public address, Matter's the random one as before | The beacon names the address it is sent from, and Matter's changes at every start | One address for both |
| The advertisement's product number, version, authentication mode and capability are build options with no usable default | Product number 0: never advertised | Values remembered from other products |
| The characteristics are those of the vendor's standard-authentication profile | Version 0004 (read), control point 0010 and authentication 0019 (write without response, notify) | Registering the service with no characteristics, which no phone could ever use; inventing a Wi-Fi configuration channel |
| The NimBLE security manager stays off; none of the NimBLE options turned off on 2026-11-30 comes back | 25 KB not spent | |
| When the vendor's advertisement fails once, the vendor side is off until the next start | Matter's advertisement is restored in the same call | Retrying, at the price of Matter's air time |
| CI builds both images a second time with the option | Two more builds per run; they are verified, measured and not published | Leaving the option unbuilt: it would stop compiling unnoticed |

**Cost**, measured by CI (run 46561502954, four builds in one run): with the
option off, both images are what they were, to the byte of raw size, static DRAM and IRAM (run
46514961532). With it on, 4,340 bytes of raw image in the default image, 472 bytes of static
DRAM, no IRAM; 57,907 bytes of raw growth are then left before the signed image no longer fits
the slot, and 14,284 bytes of static DRAM under the limit ([SIZE_BUDGET.md](SIZE_BUDGET.md), "The vendor's Bluetooth LE side,
as an option"). Every host test and all four image builds pass.

**What it replaces.** In [XIAOMI_BLE_WIFI_PLAN.md](XIAOMI_BLE_WIFI_PLAN.md) and
[MIIO_COEXISTENCE.md](MIIO_COEXISTENCE.md), the proposal of explicitly selected, mutually
exclusive commissioning windows and the statement that an extra GATT registration through the
SDK cannot route all events: the coordinator starts every advertisement itself, so every event
of a connection reaches it first. The measurement probe of the size study is not used.

**What it leaves open.** Everything a phone decides: whether the vendor's application finds and
accepts a unit that advertises a quarter of the time from a second address, with these
characteristics; the field values; the authentication (#16) and the provisioning (#17); whether
the protocol needs link-layer pairing; and the behaviour of the radio with Wi-Fi, which only a
unit shows.

## 2026-11-30: Level Control, Scenes Management and Colour Control are not built

**Decision.** The implementations of three clusters that no endpoint of the purifier has are
left out of both images. They were linked all the same, about 30 KB of code, constants and
static memory, and the size study could only estimate them from the linker map and record that
turning their three options off ends in a link error ([BLE_SIZE_STUDY.md](BLE_SIZE_STUDY.md)). The Matter data model the
unit exposes is the one it exposed before: no endpoint, device type, cluster, attribute,
command or event is added or removed. Nothing of this ran on a unit or against a controller.

**Why they were linked**, from the linker map of the image before (run 46512698120) and the
pinned sources:

1. esp-matter keeps the constructors of every cluster and of every command in two source
   files. The linker discards the constructors nothing calls, but it first resolves every name
   the two files mention, and that takes `color-control-server.cpp` and `level-control.cpp` out
   of the library: the map's list of archive members names
   `MatterColorControlClusterServerShutdownCallback`, mentioned by `esp_matter_cluster.cpp`, and
   `emberAfLevelControlClusterMoveToLevelCallback`, mentioned by `esp_matter_command.cpp`, as
   the first references. No endpoint type and no device type is involved: the purifier's
   endpoints never call these constructors, and the map shows them discarded.
2. Once such an object file is in the link, its static objects stay. Where the macro
   `MATTER_DM_PLUGIN_SCENES_MANAGEMENT` is defined, the Colour Control and Level Control servers
   each define a scene handler as a static object, and so do the On/Off and Mode Select servers,
   which the purifier does use. A static object is built by a constructor that runs before the
   application starts; the list of those constructors (`.ctors`) is kept whole, and what a
   constructor reaches cannot be discarded: the handler's table of virtual functions, through
   it the code that saves and applies a scene, through that the level and colour transition
   engines with the attribute accessors of both clusters, the scene table, the validator of
   scene values and esp-matter's scenes server.
3. esp-matter defines that macro, `MATTER_DM_PLUGIN_LEVEL_CONTROL` and the three Colour Control
   macros for every product (`zap_common/zap-generated/gen_config.h`), and compiles the legacy
   Level Control server and its own scenes glue for every product (`CMakeLists.txt`), whatever
   `CONFIG_SUPPORT_LEVEL_CONTROL_CLUSTER`, `CONFIG_SUPPORT_SCENES_CLUSTER` and
   `CONFIG_SUPPORT_COLOR_CONTROL_CLUSTER` say. With the three options off alone, the sources the
   options do remove were still called by the code the macros kept: the link error.

| Choice | Figures | Not chosen, in one line |
|---|---|---|
| A patch of esp-matter that makes the macros and the two source directories follow the three options that already exist | 2 files, 16 lines added, 3 removed (`tools/sdk-patches/unused-clusters.patch`); with the options on, the sources compiled and the macros defined are the ones of the unpatched SDK | The same from this project without touching the SDK, by a header of this project placed in front of esp-matter's and by editing the source list of its build target: it would depend on include order and on how ESP-IDF names a component's target, and no hash would pin either |
| The macros are defined as ZAP defines them: only for a cluster that is in the build | the coupling of the On/Off, Mode Select and Groups servers to scenes and to Level Control is compiled under these macros in connectedhomeip itself, with empty inline functions for the other case | Empty functions of this project under the names of the SDK's callbacks, so that the object files are never taken out of the library: about forty SDK functions replaced by name, and a duplicate definition as soon as one is missed |
| connectedhomeip is not changed for this | 0 files | Making the scene handlers something other than static objects: a change to the servers of clusters the purifier uses |
| The patch goes through the mechanism the broker patch uses, extended to a second checkout | `sdk-patches.json` names both files with the SHA-256 of the pinned and of the patched content; `tools/apply-sdk-patches.py` patches a checkout only from exactly the pinned content and refuses before it changes either checkout; `tools/check-sdk.py`, which already read every checkout named in that file, verifies the patched content at every build | A second script for the second checkout |
| The three options are off in `sdkconfig.defaults` | 3 lines; `tools/check-sdkconfig.py` holds them effective | |
| Every image is checked against the product's list of clusters | `tools/matter_clusters.py`, run by `tools/verify-firmware.py` on both images and at a release: the clusters and device types whose esp-matter constructors are linked are exactly 29 clusters and 7 device types, and the object files of the three implementations contribute no byte. `verification.json` lists both | A dump of the data model from a running node: it needs a unit, or a host build of esp-matter, which this repository does not have |

**What is different inside the unit**, and why no controller can see it. Each is a call that
ended, before, in "this endpoint has no such cluster":

- At start-up the On/Off and Mode Select servers no longer register a scene handler for
  endpoint 1, and when the power state or the mode changes they no longer tell the scenes
  server that the current scene is no longer valid. The scenes server looked for a Scenes
  Management cluster on the endpoint, found none and returned.
- When the power state changes, the On/Off server no longer asks whether the endpoint has a
  Level Control cluster to move with it. It asked the data model at run time, and the answer
  was no.
- The Groups server is created without a scenes server to tell about a removed group, as
  before: esp-matter gave it one only where the endpoint has a Scenes Management cluster.
- No scene was ever stored: the scene table is opened by the Scenes Management cluster, which
  no endpoint had, so Matter's storage holds nothing that is now orphaned.

**Evidence that the data model is unchanged.**

- The sources that build it are untouched: `main/` is not part of this change, and neither
  are the esp-matter files that hold the constructors of endpoints, clusters, attributes,
  commands, events and features.
- The esp-matter constructors linked into the image are the same before and after: 409
  functions (137 of them create attributes, 72 commands, 16 events and 52 features), compared
  by name between the maps of run 46512698120 and run 46514961532, for both images.
- `tools/matter_clusters.py` passes on both images of run 46514961532 and, given the maps of
  the image before, reports exactly the implementations that are now gone and no difference in
  clusters or device types (`tests/matter_clusters_test.py` holds the check itself, and that
  the application's sources name none of the three clusters).
- The host tests are unchanged and pass.

**What it replaces.** In [SIZE_BUDGET.md](SIZE_BUDGET.md) the row of "Tried and rejected" for
the three options and "cannot be removed without link errors" in the decision record of static
DRAM; in [BLE_SIZE_STUDY.md](BLE_SIZE_STUDY.md) the estimate "about -22,800 / about -6,300" and
"Not possible by configuration".

**Gain**, measured by CI (run 46514961532 against run 46512698120): 24,496 bytes of raw
image in the default image, 6,272 bytes of static DRAM, no IRAM. The default image has 62,247
bytes of raw growth left before the signed image no longer fits the slot, and 14,756 bytes of
static DRAM under the limit ([SIZE_BUDGET.md](SIZE_BUDGET.md), "Three unused clusters"). Every host test and both
image builds pass.

**What it leaves open.** Commissioning and operation with real controllers: that no ecosystem's
commissioner expects one of the three clusters, or the internal calls listed above, of an air
purifier cannot be shown from a build, although the unit never announced them. The patch is
bound to the pinned esp-matter commit and has to be made again when the SDK pair changes; the
build refuses any other content.

## 2026-11-30: three configuration levers that nothing depends on

**Decision.** The three levers the size study classes as safe
([BLE_SIZE_STUDY.md](BLE_SIZE_STUDY.md), "What could pay for it") are applied together, to both
images. The study built each of them alone; this is the first build with all three. Before an
option was turned off, three places were searched for a user of what it removes: the sources of
this repository (`main/`, `components/`), the sources of the pinned SDK that join it to the
image (the ESP32 platform layer of connectedhomeip, esp-matter, the ESP-IDF components named in
the rows), and the linker map of the image as it was (`main` of run 46395871317, and
the study's reference build, whose cross-reference table names every object file that refers to
a symbol). Nothing of this ran on a unit.

| Lever | What it removes | Who uses it: what the search found |
|---|---|---|
| `CONFIG_VFS_SUPPORT_DIR=n` | The functions of the VFS that work on a name or a directory: `stat`, `link`, `unlink`, `rename`, `utime`, `access`, `truncate`, `rmdir`, `mkdir`, `opendir`, `closedir`, `readdir`, `readdir_r`, `seekdir`, `telldir`, `rewinddir`, and their entries in the tables of the console, UART and null devices. `open`, `read`, `write`, `select` and the sockets stay | This repository: no call of any of them, no `fopen`, no `<dirent.h>` or `<sys/stat.h>`, no `esp_vfs_` registration; no file system is mounted. connectedhomeip `src/platform/ESP32` and esp-matter `components/esp_matter`: none. In the map, `_stat_r`, `_unlink_r`, `_rename_r` and `_link_r` are referred to by the C library's table of system calls and its `stat`, `remove` and `rename` wrappers alone, and those wrappers only by file functions of mbedTLS that are not in the image (next row); `access` only by the console's own table; `opendir`, `readdir` and `closedir` only by `mbedtls_x509_crt_parse_path`, not in the image. They were linked because the table names them, not because anything calls them. Without them the C library's entries answer "not implemented" |
| mbedTLS file functions (`MBEDTLS_FS_IO`), off through the first lever | `mbedtls_x509_crt_parse_file` and `_path`, `mbedtls_pk_parse_keyfile` and `_public_keyfile`, `mbedtls_pk_load_file`, `mbedtls_md_file`, the seed-file functions of the entropy collector and of both random generators, and the file store of PSA keys | This repository uses mbedTLS for SHA-256, MD5, AES, HMAC and for the Cloud session through `esp_tls`, with the root certificate given as bytes from `main/xiaomi_root.h`; no file function, no path. In the map none of these functions is referred to by any object file except `mbedtls_pk_load_file` by the file variant of the certificate parser, and none had a byte in the image; no PSA object file is in the image at all. The option depends on `VFS_SUPPORT_DIR` in the pinned ESP-IDF, so it is off as soon as the first lever is, and that is why the study's "directory functions" build had already lost it. It cannot be a line of `sdkconfig.defaults`: an option whose dependency is not met is absent from the configuration, and `tools/check-sdkconfig.py` accepts only effective values. `tools/verify-firmware.py` refuses an image with the option on instead, and `tests/release_policy_test.py` holds that |
| `CONFIG_MBEDTLS_PK_PARSE_EC_EXTENDED=n` | Reading an elliptic-curve key whose curve is written out as explicit parameters instead of being named (`pk_use_ecparams` shrinks from 766 to 40 bytes, and the list of supported curves it compared against leaves static memory) | The map names three users of the key parsers: the X.509 parser (`mbedtls_pk_parse_subpubkey`, for the Cloud server's chain and for the certificates Matter reads with mbedTLS), `esp_tls` (`mbedtls_pk_parse_key`, for a client key, which the Cloud client does not configure), and the Wi-Fi supplicant's key import (`crypto_mbedtls-ec.c`), of which nothing is in the image. Matter certificates name P-256; the Cloud root in `main/xiaomi_root.h` names P-256 with an uncompressed point; RFC 5480 forbids explicit parameters in certificates. What the Cloud server's own certificate looks like is not in this repository: one with explicit parameters would now fail to parse and the session would not open. That is the one risk of this entry |
| `CONFIG_MBEDTLS_PK_PARSE_EC_COMPRESSED=n` | Nothing, in this configuration | The option guards the fallback of the PSA key representation (`pk_ecc_set_pubkey_psa_ecp_fallback`), which is compiled only with `MBEDTLS_USE_PSA_CRYPTO` and without `MBEDTLS_ECP_C`; this image has `MBEDTLS_ECP_C` and reads points with `mbedtls_ecp_point_read_binary`, compressed ones included, as before. The study says a compressed point would fail to parse; with this configuration it does not. The line is kept because the study measured it and it costs nothing |
| Twelve NimBLE services off (`BT_NIMBLE_PROX_`, `ANS_`, `CTS_`, `HTP_`, `IPSS_`, `TPS_`, `IAS_`, `LLS_`, `SPS_`, `HR_`, `BAS_`, `DIS_SERVICE=n`) | The host's ready-made GATT services: proximity, alert notification, current time, health thermometer, internet protocol support, transmit power, immediate alert, link loss, serial port, heart rate, battery, device information | This repository calls no NimBLE function. The BLE manager of connectedhomeip (`src/platform/ESP32/nimble/BLEManagerImpl.cpp`) initialises `ble_svc_gap` and `ble_svc_gatt`, which are not among the twelve, and registers Matter's own service; esp-matter names none. Nothing of the twelve had a byte in the image: the linker had dropped them |
| `CONFIG_BT_NIMBLE_DTM_MODE_TEST=n` | The direct test mode procedures (`ble_gap_dtm_*`, the three test events and their row in the event table): the 248 bytes this lever saves | No caller in this repository, in connectedhomeip or in esp-matter; they were linked through the host's event table |
| `CONFIG_BT_NIMBLE_EXTRA_ADV_FIELDS=n` | Building and parsing the less common advertising fields from a field structure | The BLE manager hands its advertisement and scan response to the host as bytes (`ble_gap_adv_set_data`, `ble_gap_adv_rsp_set_data`) and never fills or parses a field structure |
| `CONFIG_BT_NIMBLE_SM_SIGN_CNT=n` | The counter of signed writes | It belongs to the security manager, which is not built (`BT_NIMBLE_SECURITY_ENABLE=n`) |
| `CONFIG_BT_NIMBLE_CHK_HOST_STATUS=n` | `ble_gap_host_check_status` and the count of configurable characteristics behind it | No caller in this repository, in connectedhomeip or in esp-matter |

**What it replaces.** In [BLE_SIZE_STUDY.md](BLE_SIZE_STUDY.md) the recommendation to apply
the three levers "when the work starts", the sum of three separate builds and the statement
that compressed points would stop parsing.

**Gain**, measured by CI (run 46512698120, against `main` of run 46395871317): 2,112 bytes of raw image in the default image, 56 bytes of static DRAM, no IRAM;
the study's three separate builds add up to 2,176. The default image has 37,751 bytes of raw
growth left before the signed image no longer fits the slot, and 8,484 bytes of static DRAM
under the limit ([SIZE_BUDGET.md](SIZE_BUDGET.md), "Three safe levers"). Every host test and
both image builds pass.

**What it leaves open.** The form of the key in the Cloud server's certificate, which only a
session with the server shows. Bluetooth commissioning and the Cloud session on a unit: no
option here touches code they run, by the searches above, but neither has been tried.

## 2026-11-30: one image for five Cloud regions

**Decision** (issue #23). The Cloud region is a property of the unit's enrollment and no longer
of the build: the OTS host and the radio country are derived from it at run time, from one
table of five regions. Until this date the image was built for radio `RO` and Cloud `de`, and
any other pair was refused. Only the host of `de` is described in this repository; nothing of
this ran on a unit or against the backend, and what the stock firmware accepts is not known
([XIAOMI_CLOUD.md](XIAOMI_CLOUD.md), "Regions").

| Choice | Figures | Not chosen, in one line |
|---|---|---|
| The regions are a table in the image | 5 regions: `de`, `i2`, `ru`, `sg`, `us`; 4 bytes each, 20 bytes of flash | Any two characters accepted and made into a host name: a typing error, or whoever writes the record, would choose the server the LAN token is sent to |
| The mainland region is not in the table | `cn` has no host | Adding it with a name without the prefix: its host is not of the form `<region>.ots.io.mi.com`, and the name is not described in this repository |
| The host is the region followed by `.ots.io.mi.com`, built per connection | 16 characters, 17 bytes on the Cloud task's stack; 15 bytes of suffix in flash, once | A table of whole names: 85 bytes for names that differ in two characters |
| The region is an optional key of the enrollment record | `region`, 16 bits, 1 NVS entry; absent means `de` | A required key: every record made so far would stop being valid. A text or blob key: 2 and 3 entries |
| It is kept in the journal field that was already there | 2 bytes, format unchanged, no migration | A key of its own outside the journal: a second owner of regional data, which the journal was made to end |
| The radio country is derived from the Cloud region, one country per region | `de`: `RO`; `us`: `US`; `i2`: `IN`; `ru`, `sg`: `01` | The country of the place where the unit stands: nothing tells the unit where that is. The country Matter's commissioner names: it changes with the controller and would have to be reconciled with the journal |
| `RO` stays the radio country of the whole region `de` | 1 country for the European server | `DE`, or a neutral European code: a different value in every journal already written, for a setting the driver treats alike |
| `01`, the driver's world-safe setting, for the two regions whose countries the driver does not list | `ru`, `sg` | Leaving them out: two of the five regions without Cloud for want of a radio code. A country next to them: a regulatory statement nobody checked |
| A region outside the table in the enrollment record turns the Cloud client off and nothing else | journal created with `de` and `cloud_enabled` 0; 1 error line | Refusing the record: Wi-Fi does not start, and with it Matter. Falling back to `de` with the Cloud on: the token of a unit of another region is offered to a server its owner did not choose |
| A region outside the table in a journal or in a change is refused as a whole | as every invalid state | Repairing it silently: the journal is never corrected by guessing |
| The radio country is set when the driver has another one, and read back | 1 read per applied configuration; 1 write at start-up and at a change of region | Setting it every time: a write to the driver while the station is associated, at every Matter network operation, with an effect nobody measured |
| A failed lookup or connection is retried at the same host | 3 to 300 s with jitter, doubling, as before | Another region's host, a remembered or compiled-in address, the UDP transport: each sends the login somewhere the enrollment does not name, and none is described for the stock firmware in this repository |
| No address is remembered between attempts | 1 lookup per attempt, at most one in 3 s | A cache of the last good address: static memory for an address that the operator may change |
| `miIO.info` does not report the region | 6 fields, unchanged | A seventh field: a client recognises this firmware by exactly six. A method of its own: flash for a value the log already names at login |
| A change of region takes effect without a restart, and nothing can commit one yet | the session ends within one 20 ms step of its task | A LAN request that changes the region: a second writer of the journal beside Matter, with rollback and radio change, untested on a unit; left for the Xiaomi producer of the broker |

**What it replaces.** In [XIAOMI_CLOUD.md](XIAOMI_CLOUD.md), [WIFI_BROKER.md](WIFI_BROKER.md)
and [MIIO_LAN.md](MIIO_LAN.md) "Radio country is RO; Cloud region is de" as a fixed policy, and
the diagnostic "require radio=RO and cloud=de". The device records count one NVS entry more,
64, with 370 and 294 entries of margin ([STORAGE_MAP.md](STORAGE_MAP.md)).

**Cost**, measured by CI: 408 bytes of raw image in the default image, no static DRAM and no
IRAM; 35,639 bytes of raw growth are left
([SIZE_BUDGET.md](SIZE_BUDGET.md), "Regions").

**What it leaves open.** Everything in the second table of "Regions" in
[XIAOMI_CLOUD.md](XIAOMI_CLOUD.md): the stock firmware's set of regions and its behaviour on an
unknown one, the hosts other than `de`, the provisioning field, and the radio on a unit. Issue
#23 stays open until a unit has logged in from two regions.

## 2026-11-29: what is reported to the Cloud, how often and for how long

**Decision** (issue #21). The MCU's event occurrences are uploaded to the Cloud session with
`event_occured`; until this date they were logged. Occurrences and property batches share the
one upload in flight the session already had, and an upload that is not acknowledged now makes
the next one wait longer. The figures are this project's: the stock firmware's are not
described in this repository beyond a flush about once a second and one second between two
reports of a property, and no unit and no account was there to observe them. Nothing of it has
run against the backend ([XIAOMI_CLOUD.md](XIAOMI_CLOUD.md), "Reports and events").

| Choice | Figures | Not chosen, in one line |
|---|---|---|
| One upload in flight for occurrences and property batches together | 1 unacknowledged message; 1.1 s after an acknowledgement before the next; unchanged for properties | A second slot for occurrences: a second message identifier, deadline and retry state in the session, to save at most 1.1 s for a notification |
| An occurrence goes before a property batch | an occurrence waits for at most one property batch already in flight: 4 s | Properties first: at connect 24 properties are three batches, 3.3 s and more, in front of an occurrence that is already up to 60 s old |
| One occurrence per message | the published message has one `siid` and one `eiid` | Several per message: no published form for it |
| A queue of 4 occurrences, the newest refused when it is full | the published model has 4 occurrences; 112 bytes each, 448 bytes of heap, only when the Cloud client is enabled | 8: twice the memory for a burst nobody has seen. Dropping the oldest instead: the queue has one writer and one reader without a lock, and the reader's entry cannot be taken from under it; the age limit empties it instead |
| An occurrence is sent for 60 s after it arrived, then not at all | 60 s; checked with and without a session | No limit: "filter door opened" hours after the door was closed again, without a time in the message to tell. 10 s: a reconnect alone takes 3 s and more |
| Three attempts for an occurrence, a refusal counted like a silence | 3 attempts, 4 s each to be answered | One attempt: one lost answer loses the notification. No limit, as for properties: an occurrence the backend refuses for good would be sent for its whole 60 s |
| After a failed occurrence a waiting property batch goes first | 1 batch, then the occurrence again | Occurrences strictly first: three attempts and their waits, 6.6 s and more, hold the state back behind a message that is not accepted |
| At least once, not at most once | an answer later than 4 s means the occurrence is reported twice | Accepting a late answer for a message already given up: the session would have to remember the identifiers of abandoned uploads. Never repeating: see one attempt |
| Up to 4 arguments and 95 bytes of them per occurrence; a larger one is not kept | the published occurrences have 0 or 1 argument; the UART line allows 21 arguments of 127 characters, 3 KiB | Room for the largest line: 3 KiB per queued occurrence for a form no published occurrence has |
| Each upload that fails in a row doubles the wait before the next | 2.2, 4.4, 8.8, 17.6, 35.2 s, then 60 s; 1.1 s again after one acknowledgement; before: 1.1 s always | Unchanged: a backend that answers the keepalive and refuses reports (an unbound unit, perhaps) would get up to 1,367 bytes every 5.1 s for as long as the unit runs. Ending the session after some failures: a reconnect does not make a refused report acceptable, and commands would be interrupted |
| Properties keep being sent until acknowledged or replaced | no limit of attempts; at most one message a minute when nothing is acknowledged | A limit as for occurrences: the state shown would stay wrong until the value changes again |
| A new session reports every property that has a fresh value | 24 properties, 3 messages; values older than 180 s are not reported | Remembering what the session before had acknowledged: the backend may have lost it with the session, and the cost is three messages per connect |
| Occurrences are kept in memory only | lost at a restart, with the count of losses | Flash: a write per occurrence for something that is worth 60 s |
| Occurrences are counted when lost, and the count is logged when it changes | 1 counter | The stock client's counters: not described in this repository |
| Not done: `_otc.ncinfo`, `_otc.ncstat`, Matter events for occurrences | | Members, timing and the meaning of the occurrences are not published; each would be a guess |

**What it replaces.** In [MIOT_PROTOCOL.md](MIOT_PROTOCOL.md) "the mb3 application adapter
currently logs events", and in [XIAOMI_CLOUD.md](XIAOMI_CLOUD.md) the retry "after at least
1100 ms" and "MIOT event uploads" among the software still missing.

**Cost**, measured by CI: 1,512 bytes of raw image in the default image, 8 bytes of static
DRAM, no IRAM; 448 bytes of heap on a unit where the Cloud client is enabled. The default image
has 36,047 bytes of raw growth left before the signed image no longer fits the slot, and 8,428
bytes of static DRAM under the limit ([SIZE_BUDGET.md](SIZE_BUDGET.md), "Cloud event uploads").

**What it leaves open.** The ten points of [XIAOMI_CLOUD.md](XIAOMI_CLOUD.md), "Reports and
events", all of which need a unit, an account or a capture; issue #21 is not closed by this.

## 2026-11-29: which MIIO methods are answered, and which are refused

**Decision** (issue #19). The MIIO dispatcher, for LAN and Cloud callers alike, now takes
`action` for two actions and the write of `13:9`; the filter reset, the motor-favourite write
and a second request in flight stay refused. Each row is a decision that can be made from the
published model of the mb3 and this repository's documents; what only a unit can settle is
listed in [MIIO_LAN.md](MIIO_LAN.md), "Evidence and remaining work", and was not guessed.
Nothing of it has run on a purifier.

| Choice | Figures | Not chosen, in one line |
|---|---|---|
| `action` is answered for toggle `8:1` and toggle-mode `8:2` | 2 of the 3 published actions; no arguments in all 3 published versions of the model and in no source otherwise; one more call undoes either; 1 UART transaction, answer within 5 s or code `-4004` | Every published action: see the next row. None: a client's toggle would fail for no reason this repository can name |
| The filter reset `4:1` stays refused | The published model gives it 0 arguments, one public configuration sends 2; it cannot be undone, since the filter counters `4:3` and `4:5` are read-only; it is needed once per filter | Sending it without arguments and letting the MCU decide: a status would be harmless, an `error` line leaves the link read-only until the MCU is reset, and a success with the wrong meaning cannot be taken back. One capture of a reset made with the manufacturer's application settles it |
| An action with arguments is refused | the UART engine sends argument-free actions; both admitted actions have none | Arguments in the engine: code and queue space for an action nobody may send yet |
| The write of `13:9` is accepted and sent to the MCU as given | range 0..65534 as published; unmodified python-miio writes 5 before every `status()`; the heartbeat writes 60 every 60 s, unchanged, so a caller's value stands for 60 s at most; measurements are read every 5 s either way and expire after 180 s | Answering success without sending it: a status the MCU never gave. Writing 60 again right after the caller: a second transaction per poll for an effect nobody has observed. Raising small values to 60: not what the caller wrote |
| A write of `13:9` alone does not take manual priority | a client that polls every 30 s would otherwise hold the automation off for good | Treating every write as a control, as before: true for the seven controls, not for this one |
| The motor-favourite write `10:7` stays refused, the read stays | 300..2300 in the published model, 2,001 values; Matter's 15 speeds are the favourite index `10:10`, 0..14, and are read back from it | Accepting it: a second speed target whose effect on `10:10` and on the mode is not known, so the speed Matter reports could be wrong without a fault |
| One request at a time, as before | 1 request in the dispatcher, 1 observed request on the UART, 8 queued behind it; 15 properties are 2 UART transactions at least 500 ms apart; a second caller gets `-32000` at once | Letting the second caller wait: the LAN task would not answer discovery or repeated datagrams meanwhile, for up to 10 s (two waits of 5 s). Whether the stock firmware serves two at once is not known |
| `miIO.info` keeps its six fields | a client recognises this firmware by exactly these six | Adding the stock firmware's network and access-point fields for clients that print them: a client would take this firmware for the manufacturer's |
| An unknown method keeps the answer `-32601`, "Method not implemented" | | The stock firmware's wording: not known from this repository |
| The property map stays at 24 of the 57 published properties | a row is 32 bytes of read-only data; a row with a wrong type or range makes the firmware reject every report that contains the property, the other values in it included | Adding the 33 others as read-only from the published model: types and ranges no unit has confirmed, with that consequence |

**What it replaces.** In [MIIO_LAN.md](MIIO_LAN.md) the "Client limitation" (the `13:9` write
refused, the client told to adapt), and in [MIOT_PROTOCOL.md](MIOT_PROTOCOL.md) "the
application exposes no action command API yet".

**Cost**, measured by CI: 676 bytes of raw image in the default image, no static DRAM, no IRAM.
The default image has 37,559 bytes of raw growth left before the signed image no longer fits the
slot; static DRAM left under the limit is unchanged at 8,436 ([SIZE_BUDGET.md](SIZE_BUDGET.md), "MIIO actions").

**What it leaves open.** The seven points of [MIIO_LAN.md](MIIO_LAN.md), all of which need a
unit; issue #19 is not closed by this.

## 2026-11-29: an image is confirmed only when its owner can reach it

**Decision.** The owner's rule: no failure may need a serial cable. Until this date a trial
image confirmed itself when Matter ran, the station had started and the MCU answered; a network
was deliberately not required. A unit that came from the stock firmware without a network
configuration and without a LAN identity (which is every unit until the stock records are
imported, issue #24) therefore kept an image nobody could talk to, with the stock application
no longer selected. Confirmation now also requires that the unit is reachable
([BOOT_HEALTH.md](BOOT_HEALTH.md), "Reachable"): an IPv4 address on the configured network,
and on it a Matter fabric, or the LAN service together with a sign of the holder of the token.

**What it changes today.** A first installation on a real unit before issue #24 ends back on
the stock firmware after three starts of 60 seconds, by design, instead of stranding the unit.

| Choice | Figures | Not chosen, in one line |
|---|---|---|
| An address, not association | IPv4 on the station, associated with the configured SSID | Association alone: it shows the password, not that traffic passes; an IPv6 link-local address is self-assigned |
| A fabric counts only together with an address | | A fabric alone: without the network a commissioned unit does not advertise over BLE, and a window opened at the unit needs the code, which is read over the LAN |
| The LAN service counts when the holder of the token was heard: a request answered in this start | a client asks every 2 s | The service merely running: a token imported wrongly would look the same, and the unit would be kept with a token nobody has |
| An update of this firmware does not wait for a request: the previous slot holds the image the record names as confirmed, which passed this rule with the same token | | Waiting for a request after every update: an update over Matter, with no LAN client running, would be rolled back every time |
| No check that the gateway answers | | A ping: routers that drop it would roll back good images, and the answered request shows more |
| 300 s per start to be reachable, 60 s as before to work; starts counted as before, so the wait for the network spans three starts | 15 minutes in all; an address normally comes within 10 s of a start; a home router restarts in 1 to 5 minutes | One wait of 15 minutes in a single start: a station that is stuck would never be started again. A longer window: an image with broken Wi-Fi would keep the unit off the network for as long |
| Without a configured network a start ends at 60 s | first installation today: about 3 minutes until the stock firmware runs again | 300 s there too: commissioning is held off during a trial, so no address can come |
| An image with nothing bootable to go back to is kept unconfirmed until reachable, and commissioning is admitted for it | | Confirming it on working alone: "confirmed" would then mean two things, and the next update would not wait for a request it never had. Keeping commissioning held off: the unit could never become reachable |
| The state is a sixth field of `miIO.info`, which clients read | `boot`: `confirmed` once the confirmation succeeded, `trial-` or `kept-` with `local`, `network`, `request`, or `confirming` (nothing missing, confirmation not yet successful) | A request of its own: more code for the same answer. An uptime of 75 s: it takes a kept image for a confirmed one |

**False roll-backs of a good update.** An update arrives over the network, so the network was
there when the download ended. A good update is rolled back only if the network goes away in
the seconds between the end of the download and the first address after the restart and then
stays away for 15 minutes, or if power is lost three times while the image waits. With an
assumed five outages a year that last that long, and half a minute for that gap, this meets
about 1 update in 200,000 (5 × 30 s in a year of 31.5 million). An outage of the power of the
whole house is not such a case: the router is back within its 1 to 5 minutes. The cost of a
false roll-back is one repeated update: the
previous image is still the confirmed one and is not put on trial again. No roll-back loop
follows from a router that is off, because without the network no update arrives either.

**What it replaces.** "Confirmed" as an uptime of 75 s, and the earlier finding that no request
reports the state of the boot health check.

**Cost**, measured by CI: 676 bytes of raw image and 8 bytes of static DRAM in the default image,
no IRAM. The default image has 38,235 bytes of raw growth left before the signed image no longer
fits the slot, and 8,436 bytes of static DRAM under its limit ([SIZE_BUDGET.md](SIZE_BUDGET.md), "Reachable before
confirmed").

**What it leaves open.** A confirmed image is not judged again: a unit whose network later
goes away for good is reached through a window opened at the unit and its Matter code, which
the owner must have kept. An update of this firmware is confirmed on an address and the running
LAN service without a request, so a network that isolates its clients is not noticed there.
The time a unit takes to get its address was not measured. No request re-selects the stock
application of a confirmed unit.

## 2026-12-11: installation is left to a separate application

**Decision** (owner). This repository ships the firmware, not an installer. A stock unit is moved
to it by the IOTLiberator application, over Wi-Fi; whoever installs it by cable builds it from
here ([BUILDING.md](BUILDING.md)). The way back for the motor controller is the stock firmware
the manufacturer still offers for download.

## 2026-11-29: MCU images are kept in `mimcu` and delivered on their own

**Decision** (install plan, stage 4). The image for the STM32 is not part of the ESP32
application. It is delivered over the authenticated LAN, kept uncompressed in the manufacturer's
`mimcu` partition together with the backup of the stock MCU firmware and of the EEPROM, and
offered to the MCU through the stock bootloader's own update window
([MCU_UPDATE.md](MCU_UPDATE.md), [STORAGE_MAP.md](STORAGE_MAP.md#mcu-image-store)). All of it
is in the image for an MCU that runs this project's firmware and in no other.

| Choice | Figures | Not chosen, in one line |
|---|---|---|
| Three fixed slots behind a label sector; a slot is a header sector and its content | label 0x1000; `app` and `stock` 0x1000 + 0x34000 each; `eeprom` 0x1000 + 0x2000; 0x6E000 of the 0x100000 bytes used | A log or a file system: three objects of known size do not need one |
| A slot exists by header CRC, commit marker written last, and SHA-256 of the content, checked at every use | header 52 bytes; one pass over at most 0x34000 bytes | Trusting a marker without reading the content back: the content is what is sent to a bootloader that checks a CRC only |
| Content left by the manufacturer is erased with the whole partition at the first write of the store, never at start-up | 256 sectors, once in the life of a unit | Erasing at the first start: a unit that never gets an MCU image would lose it for nothing, and the start would wait for it. Erasing only the slot written: the rest of a foreign image would stay beside ours |
| The digest of the image is named by the request; the image's own header and CRC are checked as well | SHA-256, 64 digits in `file_sha256` | A signature checked on the unit: the image has no verifier for one and no room was spent on it; the holder of the LAN token is the authority, as for every other request. Superseded for this project's firmware on 2026-12-02 |
| This project's MCU firmware is offered only while the stock backup verifies, unless the owner says otherwise | `without_backup` | Offering it unconditionally: the stock bootloader keeps no second image |
| A stored backup is kept against different content unless the request says `replace` | | Last writer wins: a wrong URL would cost the only way back |
| The sender offers in answer to a poll and sends only after the bootloader's own handshake | 3 offers; 5 s for a poll, 15 s for the first block request, 3 s and 8 repeats for a block, 180 s in all | Sending `update_fw` unasked, or guessing what the stock application answers: neither is specified |
| After a transfer that broke off, a new one is refused for a while | 90 s, against a 16 s wait and a 20 s window that nobody measured | No wait: a second transfer in one session of the bootloader is written behind the first |
| An update goes on although the MIIO link is unhealthy | after 15 s of waiting for a request in flight | Requiring a healthy link: an MCU waiting in its bootloader could then never be updated |
| After an acknowledged end of transfer the MIIO engine treats the MCU as restarted, and closes what an unanswered request left open | | Keeping the quarantine: it would then need the operator's word for a restart the bootloader has just announced |

**Cost** ([SIZE_BUDGET.md](SIZE_BUDGET.md), "MCU images"): the image for a stock MCU contains
none of it; it grew by 8 bytes.

**What it leaves open.** How the stock MCU application enters its bootloader is not specified
in this repository; the first installation on a stock unit is therefore untried in the plainest
sense. The comparison of the running MCU image with the one sent and the restore of the EEPROM are
not implemented (see "Restoring the EEPROM on the way back"). The comparison exists since
2026-12-09, over 91:4 and 91:5.

## 2026-11-29: one partition layout, the manufacturer's

**Decision.** "We drop our development partition layout, since we can live on the Xiaomi one."
The firmware is built for the manufacturer's partition table alone
([STORAGE_MAP.md](STORAGE_MAP.md)). The table, the bootloader and `otadata` of a unit are never
rewritten, with the one `otadata` sector of the boot health check as the only exception.

**What was dropped.** Until this date an image could also be built for a table of this project's
own, which had to be written to a unit by cable together with this project's bootloader: 24 KiB
of `nvs` shared by the system, the Wi-Fi journal and Matter, a provisioned factory partition
`fctry`, and two application slots of 0x1E0000 bytes. Its table, storage map, build selector,
provisioning tools and CI image are removed.

**What existed only there, and what replaces it.**

| Gone | In its place | Consequence |
|---|---|---|
| Per-unit attestation: a certificate and key for each unit, written to `fctry` by a provisioning tool, with the unit's passcode verifier | The record a unit draws itself at its first start, and one test attestation chain for all units, compiled into the image ([FACTORY_DATA.md](FACTORY_DATA.md)) | Units cannot be told apart by their attestation. Both were test attestation and certified nothing ([SECURITY_NOTES.md](SECURITY_NOTES.md)). The passcode is on the unit, readable over the authenticated LAN |
| Rollback by this project's bootloader: an image that was not marked valid was not started again | The application's own boot health check on the manufacturer's bootloader ([BOOT_HEALTH.md](BOOT_HEALTH.md)) | An image that fails before `app_main()` is not covered by anything of ours; that page lists what an application cannot cover |
| The identity record of an update as a condition of the healthy state | The record that names the confirmed image | The updaters still write the identity record; nothing reads it at start-up |
| Xiaomi identity (MAC, device id, LAN token) written to `fctry` by a provisioning tool | On a unit, nothing yet: the enrollment record has no writer until the manufacturer's records are imported (issue #24). On a development board, `tools/dev-enrollment.py` builds the record as an image of the device record range, written by cable ([STORAGE_MAP.md](STORAGE_MAP.md)) | MIIO LAN and the Cloud client cannot be enabled on a unit until then, and with them the onboarding payload cannot be read |
| Application slots of 0x1E0000 bytes | The stock slot, 0x160000 bytes | None: every image was already held to the stock slot ([SIZE_BUDGET.md](SIZE_BUDGET.md)) |
| A build that flashes a unit by cable | Nothing: a unit takes an application image. A bare development board is flashed with the same table by one command ([STORAGE_MAP.md](STORAGE_MAP.md)) | |

**What it settled.** A security finding of the dropped layout, that its factory-data check
seeded the Matter stack's random generator before any entropy source was on, has no code left
to apply to ([SECURITY_NOTES.md](SECURITY_NOTES.md)). The gate in front of Matter's storage no
longer has a partition to share: its floor is the one of the 16 pages of `coredump`, and it
admits eight typical fabrics, four with every table full.

## 2026-12-02: new onboarding values and the other slot, on the owner's request

**Decision.** Two LAN methods for the holder of the LAN token, with no Cloud path:
`matter.reset_onboarding` replaces the factory record, and `boot.select_other` starts the other
slot's image ([MIIO_LAN.md](MIIO_LAN.md), issues #39 and #40).

| Question | Decided | Why |
|---|---|---|
| Remove the fabrics when the passcode changes (as [FACTORY_DATA.md](FACTORY_DATA.md) specified earlier)? | No: they stay. A commissioned unit needs `keep_fabrics: true` | Fabrics use their own operational credentials, and the passcode only matters in a commissioning window. Removing them takes the factory reset, which drops the WLAN, or an untested broker path. Either can leave a unit off the network with a code nobody can read |
| Confirmation | The current manual pairing code | The caller has read what is destroyed; a stray or replayed request has not |
| Where the new values come from | The next start, inside its entropy bracket. The request only marks the record and restarts | With Wi-Fi up, the entropy rule refuses to draw; drawing anyway would weaken the passcode |
| Replacing the seal | Never in place. The new seal goes under a second key; the old one is erased, the new one written under the record's key, then the second key erased | The pinned NVS could lose a blob at one instant of its replacement (corrected since 2026-12-07, STORAGE_MAP.md). This way one complete seal is in force at every instant |
| Without entropy at that start | The old record stays in force and the mark is retried at every start | Matter starts as before; the tools report the unchanged payload |
| Restart before or after the write | The restart is admitted first, then the mark or otadata is written; the answer goes out before the restart | There is no way to cancel an admitted restart. A failed write then costs one restart and changes nothing |
| During a trial | Both methods are refused | The check owns the way back during a trial; a renewal there could be undone by a hand-over |
| While an update or an MCU job runs | Refused | The restart would cut the job, and an application update writes the other slot |
| Which other image | The caller names `stock` or `previous`; the other image's project name must agree | A request for the stock firmware never lands on an older image of this project |
| Reachability of the selected image | Ours starts on trial and comes back when it cannot be reached. Stock is admitted unverified: it ran on the owner's network before, is intact, and keeps its own records in `minvs` | Nothing of this project can watch the stock firmware. The gap is documented in [BOOT_HEALTH.md](BOOT_HEALTH.md) and shown before anything is sent |
| The record after leaving for stock | The confirmation is dropped | A later installation of the same image from the stock firmware goes on trial again instead of being taken as confirmed |
| Erasing anything | Nothing is erased | A return to stock can be followed by a new installation that finds its enrollment, factory record and Matter storage |

## 2026-12-09: a base MAC with a wrong eFuse CRC is used, as the stock firmware uses it

A stock unit (Dormitor) was found whose factory MAC in eFuse block 0 fails its CRC. The stock
firmware runs on it with that MAC. ESP-IDF 6 refuses it: `esp_efuse_mac_get_default()` returns
`ESP_ERR_INVALID_CRC`, the radio start (`esp_phy_load_cal_and_init`, from the Bluetooth LE or the
Wi-Fi start) aborts on it, and boot health gave the unit back to the stock firmware after three
starts. The emulator's eFuse is valid and never showed it.

The owner chose parity: `CONFIG_ESP_MAC_IGNORE_MAC_CRC_ERROR=y` uses the factory MAC as it is.
The unit keeps the address it had under the stock firmware, so a router's reservations still
apply. No eFuse is written. The start checks the CRC itself and shows 52, never 55, on such a
unit ([UPDATE_PROGRESS.md](UPDATE_PROGRESS.md), "The MAC CRC error"). The Xiaomi identity keeps
its own validation (`main/xiaomi_identity.c`).

## Earlier decisions, recorded where they apply

| Date | Decision | Where |
|---|---|---|
| 2026-11-28 | The Wi-Fi journal, the factory record and the Xiaomi enrollment record live in the unallocated flash between `coredump` and `minvs`, registered at start-up; the table on the unit is not touched | [STORAGE_MAP.md](STORAGE_MAP.md), "The device records" |
| 2026-11-28 | Matter's storage is not enlarged and the fabric limit stays at eight; a fabric is admitted by the room that remains ("if exactly five fit, stop at four") | [STORAGE_MAP.md](STORAGE_MAP.md), "Sizing" |
| 2026-11-28 | Static DRAM: the MIIO engine's reply buffer moves to the heap; the object pools and the property cache stay as they are | [SIZE_BUDGET.md](SIZE_BUDGET.md), "Decision record" |
| | SEC-03: test attestation, not a certified one; commissioners warn or refuse | [SECURITY_NOTES.md](SECURITY_NOTES.md) |
| | All units present one common test attestation chain | [FACTORY_DATA.md](FACTORY_DATA.md), "The common test attestation" |
