# Signed ESP32 updates on MJSTG1

The optional broker build shares the [3H OTA requestor](../../docs/OTA.md),
the authenticated LAN downloader and the [boot health state machine](../../docs/BOOT_HEALTH.md).
The RVC adapter supplies robot telemetry and a UART maintenance lease. It has no
panel, AutoCurve, MCU image or MCU programming path. The default bench image
does not enable the update service.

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

## MJSTG1 packages for 0.9.1

For a compatible Xiaomi updater use `robot_rvc_matter-xiaomi.bin`. For an
earlier compatible Matter version use `robot_rvc_matter-ota.bin`. Only the
ESP32 application changes. The Amicro firmware stays on the controller.
A separate [one-boot maintenance request](../../docs/OTA.md#one-boot-matter-backup)
can back up the full post-restoration SPI flash and readable eFuse registers
and return to the signed 0.9.1 application. This consumes the
inactive slot, so keep an original firmware backup before using it.

## First installation and later updates

On 2026-12-13 an isolated MJSTG1 Wi-Fi board running stock 2.0.8 received
a Xiaomi Cloud request to download the signed 0.1.0 ESP32 application from
its owner's LAN. The stock client checked the download CRC and the original
loader started the application in the second slot. Both Xiaomi Cloud and
authenticated miIO LAN reported 0.1.0. The owner then commissioned the
device in Apple Home. This test reused an existing Xiaomi enrollment.

The application that receives the request determines the update route.
Stock accepted the first installation. Once the RVC application is running,
its Cloud dispatcher declines `miIO.ota`. The [host regression](../../tests/rvc_miot_rpc_test.cpp)
checks two deliveries of the same request over a synthetic OTS session,
one dispatcher call and zero starts. Use Matter for routine updates.
An authenticated LAN client can also install a signed application at the
owner's request.

On the same isolated ESP32, an in-memory Amicro peer allowed the actual
application to confirm its local state. With a backup already available, an
owner LAN request installed 0.1.0 in the former stock slot. A chip-tool provider
then delivered 0.1.1 over Matter BDX. The provider observed the end-of-file
acknowledgement, apply request and matching notification for 1,376,326 bytes.
A separate CASE read returned software version 1001, three fabrics and Idle,
again after a hardware reset. A subsequent LAN restore started Xiaomi 2.0.8
and the Cloud client installed 0.1.2 with the physical UART driver. CASE then
reported 1002 on the same fabric with all three fabrics present. These
observations cover the detached Wi-Fi board. The peer simulated the motor
controller and no motor was operated.

## Replacing or restoring the OEM application

Both operations use the existing authenticated miIO LAN service. The request
contains only ESP application fields. Supply an HTTP URL on the caller's own
private IPv4 address, the MD5 of the entire served file and numeric `install`
set to 1. The two optional flags have different meanings.

| Owner's intent | Flag | File served |
| --- | --- | --- |
| Upgrade our firmware, with an empty slot or a verified previous release | Neither | Signed Matter OTA container |
| Upgrade our firmware and reuse the OEM or unknown slot | `"replace_stock": true` | Signed Matter OTA container |
| Restore the original Xiaomi program from a backup | `"restore_stock": true` | Exact OEM application plus the project signature |

Use one flag at a time. The restore package contains the 1,232,656-byte ESP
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

Use the project's pinned ESP-IDF and esp-matter checkout. In an isolated test
copy of `robot/`, supply the same disposable ECDSA test key as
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
