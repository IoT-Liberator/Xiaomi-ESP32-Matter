# Signed ESP32 updates on MJSTG1

The MJSTG1 **FULL** release uses the [shared ESP32 OTA requestor](../../docs/OTA.md),
the authenticated LAN downloader and the [boot health state machine](../../docs/BOOT_HEALTH.md).
Only the ESP32 application changes. The stock Amicro controller stays in
charge of the robot. The default developer build omits the update service.

## First installation and later updates

| Goal | File | Who handles it |
| --- | --- | --- |
| First installation from compatible Xiaomi firmware | `robot_rvc_matter-xiaomi.bin` | Xiaomi's existing updater checks its download format and CRC |
| Upgrade an earlier compatible Matter release | `robot_rvc_matter-ota.bin` | Matter OTA Provider and Requestor, or the authenticated miIO LAN updater |
| Back up the device once, then return to Matter | `xdumper-matter-ota.bin` | [Authenticated LAN maintenance](../../docs/OTA.md#one-boot-matter-backup) |
| Return to Xiaomi firmware and keep running it | Exact 2.0.8 application signed for the installed build | [Authenticated LAN restore](#replacing-or-restoring-the-oem-application) |

**Before reusing the original slot**, check your recovery options. The
public release provides the verification key. It includes neither the OEM
image nor a signature for that image. A personal backup alone cannot
supply the signed package required by the LAN restore operation. If
you depend on switching back to the original slot, preserve that slot.

The signed application `robot_rvc_matter.bin` is the payload inside the
two installation packages. Keep an original backup before installing or
reusing the inactive slot. The 0.9.2 application reports software version
9002. A normal update needs a newer image for this product. A one-boot
backup requires the matching XDUMPER version and returns to the previous
Matter image. The backup covers the complete SPI flash after restoring
the previous boot selection, plus the readable eFuse registers.

The [OTA build configuration](../sdkconfig.ota) enables ESP-IDF ECDSA
signature checks during updates. Hardware Secure Boot is disabled.
Installing the application preserves the original bootloader, partition
table and eFuses. The Xiaomi transport CRC checks file integrity.

The active application determines the available route. Stock 2.0.8 on
an isolated MJSTG1 Wi-Fi board accepted a first installation of earlier
firmware. That board also exercised a Matter BDX update with a simulated
Amicro peer and a LAN restore. These trials cover earlier builds.
Once FULL is running, its [Cloud dispatcher](../../tests/rvc_miot_rpc_test.cpp)
declines `miIO.ota`. Use Matter or authenticated miIO LAN for updates.

## Interruptions during a LAN download

On MJSTG1 the HTTP reader allows five seconds of inactivity during connection
and headers, and 15 seconds while receiving the body on that same connection.
The existing five-minute limit covers the entire job. A closed socket, an
expired deadline or an invalid image still aborts the update. There is no
automatic retry. The purifier keeps its five-second inactivity limit.

On failure the RVC console records the stage, numeric code when available,
HTTP body bytes copied and application bytes successfully written. These
counts can differ because of the container header and incomplete reads.
The percentage reported to the owner is rounded down from completed writes.
A timeout indicates a stalled read and does not identify what delayed the data.

## Replacing or restoring the OEM application

For both LAN operations use the authenticated `miIO.ota` method. The request
contains only ESP application fields. Supply an HTTP URL on the caller's own
private IPv4 address, the MD5 of the entire served file and numeric `install`
set to 1.

| Owner's intent | Flag | File served |
| --- | --- | --- |
| Upgrade our firmware, including when the inactive slot holds OEM firmware | Neither | Signed Matter OTA container |
| Restore the original Xiaomi program from a backup | `"restore_stock": true` | Exact OEM application plus the project signature |

The optional `replace_stock` field is accepted for older clients.
An authenticated owner update can reuse the inactive OEM slot without it.
The restore package contains the 1,232,656-byte ESP
application from MJSTG1 2.0.8, including its embedded digest, followed by
a 68-byte IDF ECDSA v1 signature verifiable by the installed application.
The [pinned SHA-256](../main/rvc_stock.h) covers the original executable.
The same IDF signature checks apply to both paths. Keep personal flash
backups, signatures and keys outside the repository. A whole flash dump,
a bare OEM binary and the CRC-wrapped first-install file cannot be used as
restore packages. The first-install CRC is for the Xiaomi downloader only.

The restore writes only the inactive ESP application and selects it through
the SDK after verification. Wi-Fi, Xiaomi enrollment and Matter storage stay
in place. Stock does not serve the Matter endpoint. Returning to a compatible
Matter build makes retained fabrics available again. Keep the backup because
the next signed Matter update can reuse the known OEM slot.

## Build two test images

These A/B versions are synthetic upgrade fixtures. Use the project's pinned
ESP-IDF and ESP-Matter checkout. From `robot/` inside a disposable copy of the
repository, supply the same disposable ECDSA test key as
`ota-signing-key.pem` for both builds. Keep it outside source control and
artifact archives. No device credentials, eFuse changes, or bootloader replacement
are required for the simulator.

```sh
idf.py -B build-a -DRVC_BENCH_J1=OFF \
  '-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.ota' \
  -DSDKCONFIG="$PWD/build-a.sdkconfig" \
  -DPROJECT_VER=0.1.0 -DPROJECT_VER_NUMBER=1000 build
idf.py -B build-b -DRVC_BENCH_J1=OFF \
  '-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.ota' \
  -DSDKCONFIG="$PWD/build-b.sdkconfig" \
  -DPROJECT_VER=0.1.1 -DPROJECT_VER_NUMBER=1001 build
```

The version number is `major * 1000000 + minor * 1000 + patch`. Each field
is in 0–999. Use fresh SDK configuration files so that the OTA overlay applies.
Enabling OTA is independent of enabling the cloud transport or MiOT commands.
Build and simulation do not install anything on a physical board.

## Admission and recovery

- The Matter requestor and the LAN updater share the same exclusive maintenance
  lease. On explicit cancellation or entry into Idle, the RVC driver cancels
  the download, apply and watchdog timers immediately. It keeps the lease
  until the one-second cleanup timer runs on CHIP, giving the queued BDX
  `Abort` work a turn to close the image. If both callbacks arrive, either
  order schedules a single release. A new offer during cleanup is declined
  without disarming the timer. Before boot selection, both update paths
  require the UART engine to quiesce.
- In the RVC requestor, BDX end-of-file and the ESP32 image check are separate
  events on the CHIP task. The driver accepts either order. It sends a single
  `ApplyUpdateRequest` only after both events succeed. If the ESP32 rejects
  the image, the driver cancels the download. A later callback from the same
  cancelled operation cannot start an apply. On a completed transfer, verify
  the new software version over CASE and, when the provider is discoverable,
  the provider's `NotifyUpdateApplied` event.
- Only a local authenticated `miIO.ota` request may supply a private HTTP origin
  at its own IPv4 address. The payload is the Matter container
  `robot_rvc_matter-ota.bin`. The MD5 is over the whole container. The downloader
  also checks the product, version, application descriptor and SHA-256, then
  asks ESP-IDF to validate the application signature. Transport checksums alone
  never authorize installation.
- An active trial blocks both transports. When no verified rollback is
  available and the board reports `kept-local`, an explicit LAN restore can
  recover the board even without Amicro. This never marks the image healthy.
  An interrupted restore can leave an unknown slot. The owner can submit the
  restore again and the download starts from the beginning.
- After confirmation the Matter requestor accepts an empty slot, a verified
  previous image of the same project, or the OEM application identified by
  its full pinned digest. It refuses unknown images. An OEM image never
  qualifies as the automatic rollback target of a failed trial.
- A new boot needs the broker and a synchronized MIoT cache with status, fault,
  battery and charging state. The shared state machine also checks reachability
  according to the saved station, fabric, commissioning window and LAN status.
  An isolated ESP32 without an Amicro peer cannot satisfy the local test.
- The application allows 60 seconds for local health and up to 300 seconds for
  network reachability when configured. The SDK rollback bootloader can return
  to a valid image on the first reset of a pending trial. The application also
  counts failed starts for loaders without this behavior. Its own fallback
  checks the previous image with ESP-IDF, selects it through the SDK and reads
  back the selection. Failure to select keeps the update lock for a later retry.
- Automatic fallback requires a different ELF SHA-256 in the other application's
  descriptor. Two copies of the same unconfirmed build would otherwise restart
  each other's trial. Without Amicro, the duplicate stays in `kept-local`
  and still needs the normal health evidence for confirmation. Different builds
  can share a version string. After confirmation, a verified duplicate remains
  eligible for owner-directed updates and slot selection.

## Run locally

From the repository root, `bash robot/tests/run-ota.sh` exercises the RVC adapter,
the shared health logic, the Matter requestor and lease cleanup with SDK test
doubles and address/undefined behavior sanitizers. It needs C and C++ compilers,
pkg-config and OpenSSL.

For a signed download test on macOS, use the [esp-emu environment](../../sim/e2e/README.md)
with Bumble installed, `ESP_EMU` pointing to the emulator and `ESP_EMU_COSIM`
pointing to its `tools/cosim_tcp`. The fixture starts a disposable virtual unit for
each case and runs an HTTP server and authenticated miIO client on loopback.
It uses the macOS sandbox provided by the shared emulator launcher. No LAN host
port is exposed, and the original flash and eFuses are never inputs.

```sh
python3 -B -m sim.rvc.ota robot/build-a robot/build-b
```

| Case | Expected observation |
| --- | --- |
| `upgrade` | A accepts B, B confirms with simulated Amicro, then B starts confirmed again after a reset |
| `rollback` | A accepts B, B stays in `trial-local` without Amicro and resets itself, then A starts confirmed |
| `downgrade` | B rejects the older A container after fetching its header, then B starts confirmed again after a reset |
| `same-version` | A rejects its own container before writing any payload and starts confirmed again after a reset |
| `interrupted` | HTTP ends halfway through the new container, the partial write fails and A starts confirmed after a reset |

Use `--case` to run a single case. For the separate `--case wrong-key` negative test,
pass a separate build directory as the second argument. It contains the same
newer application signed with an independent, disposable key. The guest must report failure after
100% of the payload was written, retain A and boot A again. The test checks authenticated firmware versions,
boot status, guest boot offsets and fault markers. It covers the SDK bootloader and
a signed container delivered over simulated miIO. It does not qualify the original
Xiaomi bootloader, a stock-to-custom update, a Matter Provider transfer, Xiaomi
Home enrollment or physical hardware.
