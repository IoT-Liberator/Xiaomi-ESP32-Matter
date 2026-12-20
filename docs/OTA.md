# ESP32 updates over Matter and miIO LAN

## 0.9.1 downloads

[**Release v0.9.1**](https://github.com/IoT-Liberator/Xiaomi-ESP32-Matter/releases/tag/v0.9.1) uses Matter software version **9001**. Choose the row by product identity, then choose a column
by the firmware that is running *now*. The six ESP32 projects share the development
VID/PID `FFF2/8001`. Serve one product at a time to the intended node. Keep the
original firmware backup before replacing a slot.

| Device | From compatible Xiaomi firmware | From an earlier compatible Matter build |
| --- | --- | --- |
| 3H · mb3 | `airpurifier_3h_matter-xiaomi.bin` | `airpurifier_3h_matter-ota.bin` |
| Robot · MJSTG1 | `robot_rvc_matter-xiaomi.bin` | `robot_rvc_matter-ota.bin` |
| Elite · meb1 | `airpurifier_meb1_matter-xiaomi.bin` | `airpurifier_meb1_matter-ota.bin` |
| 4 · mb5 | `airpurifier_mb5_matter-xiaomi.bin` | `airpurifier_mb5_matter-ota.bin` |
| 4 Pro · vb4 | `airpurifier_vb4_matter-xiaomi.bin` | `airpurifier_vb4_matter-ota.bin` |
| Smartmi · za1 | `airpurifier_za1_matter-xiaomi.bin` | `airpurifier_za1_matter-ota.bin` |

The plain `.bin` for each product is the signed application. The Xiaomi download
appends a four-byte CRC to that application. The Matter file wraps the same
signed ESP32 application in a CHIP header with a SHA-256 digest. The installed
updater must support its format, slot map, project and signature. A successful
package check does not demonstrate acceptance by a specific OEM version.

The last four profiles have separate simulator and candidate project names.
A `_sim` application cannot establish a supported upgrade path to a `_matter`
candidate. Hardware tests of these candidates are pending. The controller transfer
files in `mcu-simulator-0.9.1.zip` are for [Renode only](MCU_UPDATE.md).
These ESP32 builds leave the attached controller firmware in place.

## One-boot Matter backup

The owner of a device running 0.9.1 can select the same-version
`xdumper-matter-ota.bin` through [authenticated LAN maintenance](MIIO_LAN.md#one-boot-application-backup).
Upgrade 0.9.0 with the correct regular Matter image first. The regular Matter
Provider and `miIO.ota` continue to require a newer release of the installed
project. The maintenance app has a different descriptor and is never offered as
a routine upgrade.

The device verifies the retained signature before selecting the temporary
application. That application selects the previous Matter slot for reboot and
offers the complete post-restoration SPI flash and readable eFuse registers over authenticated BLE. The job replaces the contents of
the inactive slot. Preserve the OEM backup first. See the [XDUMPER client guide](https://github.com/IoT-Liberator/Xiaomi-ESP32-XDUMPER/blob/v0.9.1/docs/BACKUP.md)
for the scope of each backup.

## Previous release 0.9.0

[ESP32 release v0.9.0](https://github.com/IoT-Liberator/Xiaomi-ESP32-Matter/releases/tag/v0.9.0)
uses software version **9000** for both applications. Match the model and project before
choosing the file. The two products share the development VID/PID `FFF2/8001`.

| Product | Signed ESP32 application | Matter Provider or authenticated LAN update | Verification report |
| --- | --- | --- | --- |
| Mi Air Purifier 3H · `zhimi.airpurifier.mb3` | `airpurifier_3h_matter.bin` | `airpurifier_3h_matter-ota.bin` | `verification.json` |
| Mi Robot Vacuum-Mop Essential · MJSTG1 · `mijia.vacuum.v2` | `robot_rvc_matter.bin` | `robot_rvc_matter-ota.bin` | `robot-verification.json` |

For an update from an earlier compatible Matter build, serve the **`-ota.bin`** file.
Its payload is the exact signed application in the second column. The report lists
`app_sha256` for the application and `ota_sha256` for the entire container. Both
applications use the two original ESP32 slots. An OTA update leaves the bootloader,
partition table and eFuses untouched. A first installation from Xiaomi firmware uses
the original client's download format. See the [MJSTG1 installation and restore notes](../robot/docs/RVC_OTA.md).

Updating the ESP32 leaves the attached controller's firmware alone. The 3H has a
[separate STM32 update procedure](MCU_UPDATE.md) for `app-3h.signed.slot.bin`.
The robot retains its original Amicro firmware. Elite (`meb1`), 4 (`mb5`), 4 Pro
(`vb4`) and Smartmi (`za1`) are **emulator-only** profiles in 0.9.0. They have
no hardware OTA release.

## Signing and release checks

The [release workflow](../.github/workflows/release.yml) signs the ESP32 applications
with the retained `OTA_SIGNING_KEY_PEM` in the `firmware-release` environment.
It builds the matching XDUMPER revision in a separate read-only job. Only the
full-backup companion reaches the signing step. The release includes
`esp32-signing-public.pem` for offline verification of signed application files.
The installed application must trust that signing identity. A bench build can use a
different key, and CI development builds use disposable keys. Matching version
numbers or project names alone cannot establish compatibility.

The 3H build also embeds the public key for the STM32 updater. The release includes
that key as `mcu-signing-key.pub.pem`, along with the 3H source hashes and coverage
reports. Use the public key to verify the **STM32** image. The ESP32 OTA signature
is checked independently.

For local builds, use the [pinned SDK pair](BUILDING.md) and retain your original
ESP32 signing key. `tools/verify-firmware.py` checks the 3H build.
`tools/build-rvc-release.sh v0.9.1` builds MJSTG1 FULL from the v0.9.1 checkout and calls
`tools/verify-rvc-release.py`. FULL includes MIoT control, Xiaomi Cloud and
Xiaomi Home setup through the device's SoftAP. The release excludes the simulated
Amicro peer, lab provisioning adapters and the 16.e1 diagnostic.

## Matter OTA test procedure

1. Start with a commissioned device running an earlier compatible build. On a
   controlled network, run the pinned connectedhomeip `chip-ota-provider-app` for
   Linux. Pass the matching `-ota.bin` to `--filepath`.
2. Commission the provider into the same fabric. Configure its ACL to permit the
   device's node ID to read the OTA Provider cluster (`0x29`) over CASE. Avoid
   wildcard access on a shared network.
3. Announce the provider with
   `chip-tool otasoftwareupdaterequestor announce-ota-provider <provider-node> 0 0 <device-node> 0`.
   The third argument selects the provider endpoint, normally 0 for the example.
   Check the arguments with the pinned SDK's chip-tool.
4. Observe download, signature validation, apply and reboot. Read the new software
   version over CASE and confirm that the original fabric still works. For 0.9.1,
   expect 9001. The update checks signature, identity and version independently of
   clock synchronization ([host tests](../tests/matter_ota_test.cpp)).
5. In a test setup, exercise rejected signatures, same or older versions, interrupted
   downloads, network loss and a missing controller response. The application
   checks local startup and readback within 60 seconds. A failed trial can revert
   to a verified previous application. See [boot health](BOOT_HEALTH.md) and
   [MJSTG1 recovery](../robot/docs/RVC_OTA.md#admission-and-recovery) for the
   reachability checks and behavior when a rollback target is unavailable.

The SDK's `examples/ota_provider` also supports an ESP32 provider.
See the [OTA Requestor guide](https://docs.espressif.com/projects/esp-matter/en/latest/esp32/ota.html)
and the [pinned CHIP OTA Provider](https://github.com/espressif/connectedhomeip/tree/93abd8e6891bb578ea63254fb29d099936f345c8/examples/ota-provider-app).

## Local updates and recovery

Authenticated [miIO LAN](MIIO_LAN.md#authenticated-local-ota) uses the same
`-ota.bin`. The client supplies the URL and the MD5 of the entire container.
The downloader verifies the payload SHA-256, project, version and application
signature. The MJSTG1 FULL application declines Xiaomi Cloud update requests.
[Replacing a stock slot and restoring Xiaomi firmware](../robot/docs/RVC_OTA.md#replacing-or-restoring-the-oem-application)
are separate operations with different payloads.

Both transports reserve maintenance access during an update. UART control continues
during download. Apply waits for an idle transport and pauses traffic for restart.
On the 3H, apply retries up to 15 times at one-second intervals. An asynchronous
`kOtaApplyFailed` cancels the update and releases the pause. A 20-second watchdog
cancels an unapplied image or completes the intended restart after a successful
boot-partition switch.

## Release version policy (0.4.1 onward)

Since 0.4.1 the project uses canonical stable SemVer with each component in 0..999.
The numeric OTA version is `MAJOR * 1000000 + MINOR * 1000 + PATCH`. The value
`0.0.0` is reserved. Legacy local 0.4.0 used number 4, followed by 4001 for 0.4.1.
Do not renumber an already distributed image.

The serialized release job rejects a tag that differs from the source version or
fails to exceed every previously published stable version. It reads non-draft
releases and stops on API errors. Prerelease labels are outside this comparison.
Both verifiers check the application signature, ESP project and version, OTA magic,
length, VID/PID, numeric and string versions, SHA-256 and exact payload. The 3H
verifier also tests rejection of a deliberately corrupted application.

## Evidence

Earlier hardware tests include a [3H LAN update](MIIO_LAN.md) and a
[Matter transfer on a detached MJSTG1 board with a simulated Amicro](../robot/docs/RVC_OTA.md#first-installation-and-later-updates).
The [assembled robot](../robot/README.md#assembled-robot) also booted after a LAN
upgrade from 0.8.1 to 0.8.2. An earlier 0.9.1 candidate completed a one-boot
backup and returned to Matter on two 3H units and one MJSTG1. The ESP32
applications changed after that test. The verification reports cover the release
files. Physical testing of those exact builds remains pending.
