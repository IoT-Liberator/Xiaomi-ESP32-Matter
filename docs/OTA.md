# ESP32 updates over Matter and miIO LAN

## 0.9.2 downloads

[**Release v0.9.2**](https://github.com/IoT-Liberator/Xiaomi-ESP32-Matter/releases/tag/v0.9.2) uses Matter software version **9002**. Choose the row by product identity, then choose a column
by the firmware that is running *now*. The six ESP32 projects share the development
VID/PID `FFF2/8001`. Serve one product at a time to the intended node. Keep the
original firmware backup before replacing a slot. For a [first installation
on 3H](XIAOMI_BLE_WIFI_PLAN.md#first-installation-on-a-3h), leave the
original Wi-Fi network available through the trial boot.

**MJSTG1 recovery.** The [persistent LAN restore](../robot/docs/RVC_OTA.md#replacing-or-restoring-the-oem-application)
requires the exact OEM 2.0.8 application and a matching trusted signature.
The public release supplies neither. A full backup alone cannot replace that
signature. Preserve the original slot if you rely on it for a return to Xiaomi.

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
files in `mcu-simulator-0.9.1.zip` are for [the simulator only](MCU_UPDATE.md).
These ESP32 builds leave the attached controller firmware in place.

## One image for all purifiers

The current development source builds one purifier application, `airpurifier_matter`.
It can [automatically replace the original or an older MCU application](MCU_UPDATE.md#by-itself)
without a backup. Preserve the controller firmware separately before installing it.

| Running now | File |
| --- | --- |
| Compatible Xiaomi firmware | `airpurifier_matter-xiaomi.bin` |
| `airpurifier_matter` | `airpurifier_matter-ota.bin` |
| An image for one model, 3H or 4 Pro | `airpurifier_3h_matter-ota.bin` or `airpurifier_vb4_matter-ota.bin` |

The files of the last row hold the same application under the [old name](UNIFIED_IMAGE.md#over-an-image-for-one-model),
once. For Elite, 4 and Smartmi no such file is published, because this firmware has not run on them.

### Reinstalling an experimental 0.9.4 build

The experimental selector image and the Operating Profiles image both report
9004. The Matter OTA Provider requires a higher software version. For a
unified purifier already on the experimental image, use the signed
`airpurifier_matter-ota.bin` through [authenticated LAN OTA](MIIO_LAN.md#authenticated-local-ota)
with `"same_version": true`. Product, signature and boot checks still apply.
This option cannot downgrade a device running a later build such as 9005.
After reboot, [rediscover the layout](MATTER_ENDPOINTS.md#registry-and-visibility)
on each fabric before resuming automations.

The controller updater ignores build suffixes when comparing versions.
If the MCU also runs an experimental 0.9.4 and needs a different build,
use the [manual MCU procedure](MIIO_LAN.md#mcu-images) with the signed
file for that model. Keep the original backup. Check the full build
identifier after boot. The ESP32 reinstallation flag applies only to
the ESP32 application.

## One-boot Matter backup

On Matter firmware 0.9.1, 0.9.2 or 0.9.4, select the matching release’s
`xdumper-matter-ota.bin` through [authenticated LAN maintenance](MIIO_LAN.md#one-boot-application-backup).
Upgrade older firmware with the correct regular Matter image first. Regular Matter OTA requires a newer release. LAN OTA also accepts an explicit reinstall where supported. The maintenance app has a different descriptor and is never offered as
a routine upgrade.

The device verifies the retained signature before selecting the temporary
application. That application selects the previous Matter slot for reboot and
offers the complete post-restoration SPI flash and readable eFuse registers over authenticated BLE. The job replaces the contents of
the inactive slot. Preserve the OEM backup first. See the [XDUMPER client guide](https://github.com/IoT-Liberator/Xiaomi-ESP32-XDUMPER/blob/75de39950c00198a03424577d16319700ce81540/docs/BACKUP.md)
for the scope of each backup.

An ordinary ESP32 update writes the inactive application slot and updates boot selection. It keeps the existing partition table, bootloader and eFuses. The 3H has a [separate MCU update procedure](MCU_UPDATE.md). See the [MJSTG1 installation and restore notes](../robot/docs/RVC_OTA.md) for the robot.

## Signing and release checks

The [release workflow](../.github/workflows/release.yml) signs the ESP32 applications
with the retained `OTA_SIGNING_KEY_PEM` in the `firmware-release` environment.
It builds the matching XDUMPER revision in a separate read-only job. Only the
full-backup companion reaches the signing step. The release includes
`esp32-signing-public.pem` for offline verification of signed application files.
The installed application must trust that signing identity. A bench build can use a
different key, and CI development builds use disposable keys. Matching version
numbers or project names alone cannot establish compatibility.

The purifier image also embeds the public key for the controller updater. The release includes
that key as `mcu-signing-key.pub.pem`, along with the source hashes and coverage
reports. Use the public key to verify the **STM32** image. The ESP32 OTA signature
is checked independently.

For local builds, use the [pinned SDK pair](BUILDING.md) and retain your original
ESP32 signing key. `tools/verify-firmware.py` checks the purifier image.
`tools/build-rvc-release.sh v0.9.4` builds MJSTG1 FULL from the 0.9.4 sources and calls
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
   version over CASE and confirm that the original fabric still works. For 0.9.4,
   expect 9004. The update checks signature, identity and version independently of
   clock synchronization ([host tests](../tests/matter_ota_test.cpp)).
5. In a test setup, exercise rejected signatures, same or older versions, interrupted
   downloads, network loss and a missing controller response. The application
   checks local startup and readback within 60 seconds. A failed trial can revert
   to a verified previous application. See [boot health](BOOT_HEALTH.md) and
   [MJSTG1 recovery](../robot/docs/RVC_OTA.md#admission-and-recovery) for the
   reachability checks and behavior when a rollback target is unavailable.

The SDK's `examples/ota_provider` also supports an ESP32 provider.
See the [OTA Requestor guide](https://docs.espressif.com/projects/esp-matter/en/latest/esp32/developing.html#matter-ota)
and the [pinned CHIP OTA Provider](https://github.com/espressif/connectedhomeip/tree/0998b87db7aeed765852b778e79cb7d2afb1f909/examples/ota-provider-app).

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

## Release version policy

Stable versions use three components in 0..999. The numeric OTA version is
`MAJOR * 1000000 + MINOR * 1000 + PATCH`. The value `0.0.0` is reserved.
Keep the original number of each distributed image.

The serialized release job rejects a tag that differs from the source version or
fails to exceed every previously published stable version. It reads non-draft
releases and stops on API errors. Prerelease labels are outside this comparison.
Both verifiers check the application signature, ESP project and version, OTA magic,
length, VID/PID, numeric and string versions, SHA-256 and exact payload. The 3H
verifier also tests rejection of a deliberately corrupted application.

## Test coverage

Earlier hardware tests include a [3H LAN update](MIIO_LAN.md) and a
[Matter transfer on a detached MJSTG1 board with a simulated Amicro](../robot/docs/RVC_OTA.md#first-installation-and-later-updates).
The [assembled robot](../robot/README.md#assembled-robot) also booted after a LAN
upgrade from 0.8.1 to 0.8.2. An earlier 0.9.1 candidate completed a one-boot
backup and returned to Matter on two 3H units and one MJSTG1. The ESP32
applications changed after that test. The verification reports cover the release
files. Physical testing of those exact builds remains pending.
