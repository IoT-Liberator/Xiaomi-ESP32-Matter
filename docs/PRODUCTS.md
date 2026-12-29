# ESP32 product profiles

The current development source targets **five purifier profiles and one robot**.
For the separate applications distributed in 0.9.2, see the [release package table](OTA.md#092-downloads).
Each ESP32 runs Matter and communicates with its own controller over UART.
The controller operates the motors, sensors and physical controls. Choose
the ESP32 application by the device's exact Xiaomi model.

## What you can control

| Profile | Standard Matter | Project-specific Matter features | Available through other interfaces |
| --- | --- | --- | --- |
| [All five purifiers](MATTER_FEATURES.md) | Power, fan speed and Step, Sleep Wind, mode selection, operating state and faults, filter life, air quality, PM2.5, temperature, humidity, power and energy estimates, Identify with a supporting MCU | Child lock, display brightness, buzzer, local schedules, calibration and diagnostics | [miIO LAN](MIIO_LAN.md) for MIoT properties, onboarding information and maintenance |
| [AutoCurve](AUTO_CURVE.md), all five purifiers | Mode Select on EP1 controls the appliance mode. The PM2.5 average requires a controller with the curve capability. | On the [Operating Profiles layout](MATTER_ENDPOINTS.md), [Operating Profiles](OPERATING_PROFILES.md) on EP1 configures profiles, contexts and rules outside safe mode. The MCU needs the curve capability to apply them. | None |
| All five purifiers | The features above | The features above | [Controller image management](MCU_UPDATE.md) over authenticated LAN and the UART sender |
| [MJSTG1 FULL](../robot/docs/RVC_MAPPING.md#coverage-by-interface) | Auto, Edge and Spot cleaning, Idle, suction, Pause, Resume, Go Home, state, errors and completion events, Identify, battery and charging | Only the common LAN access command below | [MIoT RPC](../robot/docs/MIOT_RPC.md) for water level, direction, alarm, volume, language, Do Not Disturb, cleaning totals, consumables and resets |

All six profiles have a standard OTA Requestor. Endpoint 1 also exposes
[GetOrProvisionLanToken](MIIO_LAN_TOKEN_MATTER.md) in the manufacturer
cluster `0xFFF2FC00`. It requires a timed request from a Matter
administrator. Controllers need explicit support for this command and
the other manufacturer features.

**Implementation limits.** Purifiers expose filter condition without a
Matter filter reset. Electrical values are estimates. PM1 and
PM10 exist only [where the particle sensor supplies them](MATTER_FEATURES.md#pm1-and-pm10).
The Identify panel effect requires service 91 capability 64.
The robot has no Matter room selection, Service Area, map, cleaning history,
countdown or operational phases. There is no Amicro firmware updater.

**Xiaomi Home setup.** [FE95 advertising](XIAOMI_BLE.md) requires a nonzero
Xiaomi BLE product number. The current Smartmi simulator supplies none.
MJSTG1 uses its own setup hotspot.

**Test coverage.** The Matter applications for Elite, 4 and Smartmi have simulator
coverage only. A 0.9.3 development build runs on [one 4 Pro](#4-pro-hardware-evidence). A successful simulated boot and a miIO readback do not establish phone
commissioning or physical compatibility. The [robot guide](../robot/README.md#assembled-robot)
separates earlier hardware results from simulated docking and charging.
A controller may display only a subset of a device's standard clusters.

## Purifier profiles

The root application is [one image for the five purifiers](UNIFIED_IMAGE.md),
`airpurifier_matter`. It finds the model at the start. The shared
[product adapter](../products/zhimi.airpurifier.mb3/application.c) uses
[model constants](../main/purifier_profile.h) and a [UART mapping](../main/purifier_wire.h).
The ESP32 reads back the controller's state after writes.

| Product | Selector | Xiaomi model | Favorite maximum | Preset |
| --- | --- | --- | ---: | --- |
| 3H | `mb3` | `zhimi.airpurifier.mb3` | 15 | Yes |
| Elite | `meb1` | `zhimi.airp.meb1` | 15 | Yes |
| 4 | `mb5` | `zhimi.airp.mb5` | 12 | Yes |
| 4 Pro | `vb4` | `zhimi.airp.vb4` | 12 | Yes |
| Smartmi | `za1` | `zhimi.airpurifier.za1` | 15 | No |

The selector names a model in the simulators and in the names of controller files.

Mode Select offers Auto (0), Sleep (1), Favorite (2), Preset (3, called
Manual on the MCU) and Cooperative Auto (4). Smartmi skips Preset and retains
the value 4 for [Cooperative Auto](COOPERATIVE_AUTO.md). It requires a v1 companion and opts in without changing the motor mode.
The image has AutoCurve and the [controller updater](MCU_UPDATE.md) for all of them.
The [paired simulations](../sim/purifiers/README.md) load the controller image of each model directly into CortexSim.

## 4 Pro hardware evidence

On 2026-12-24, one `zhimi.airp.vb4` running Xiaomi firmware 2.2.10 with
controller version 0027 accepted the [XDUMPER 0.9.2](https://github.com/IoT-Liberator/Xiaomi-ESP32-XDUMPER/releases/tag/v0.9.2)
Xiaomi package through the stock OTA path. The same unit later started a 0.9.3
development build of the Matter application and joined two Matter fabrics.
The 0.9.2 application [restarts without end](../CHANGELOG.md) on this unit.
The table describes the backup and the original flash layout.

| Check | Result |
| --- | --- |
| Backup | 4 MiB over BLE in 6 min 17 s. The device and local SHA-256 digests match, with zero read or CRC errors. |
| Return | XDUMPER verified its copy of the original application. The unit restarted on Xiaomi 2.2.10. |
| Partition table | Same partitions as the 3H, without an MD5 entry, with two `0x160000` application slots at `0x10000` and `0x170000` |
| Bootloader | Differs from the one on the 3H unit used for comparison |
| Chip | Classic ESP32 revision 1, single core, 4 MiB flash |
| eFuse protection | Secure boot and flash encryption are disabled |
| `mimcu` partition | Empty. The backup contains no controller firmware. |

These observations cover one unit.

## Robot profile

The [robot project](../robot/README.md#product-selection) builds
`robot_rvc_matter` for `mijia.vacuum.v2` (MJSTG1). The FULL profile includes
the persistent Wi-Fi broker, Xiaomi Home SoftAP setup, Cloud and LAN
control, UART diagnostics and signed ESP32 updates. The default developer
build omits the setup listener, Cloud, MIoT writes and OTA. The volatile
J1 profile is for isolated serial tests.

## Release version and device names

The purifier and robot builds share [ESP32 version defaults](../CMakeLists.txt).
Run `python3 -B tools/release-version.py --defaults` in the repository to print
the current pair. The [version guide](VALIDATION.md#images-and-versions)
distinguishes source defaults, downloads and local builds.
The shared test VID/PID `0xFFF2/0x8001` does not distinguish the models.
Check Basic Information ProductName and the Xiaomi model before choosing a file.

A [normal OTA update](OTA.md) requires a newer signed image for the same
product. [One-boot XDUMPER maintenance](OTA.md#one-boot-matter-backup)
uses the signed companion matching the installed version. Purifiers can [update the MCU automatically](MCU_UPDATE.md#by-itself) using the version in [mcu-release.txt](../mcu-release.txt).

The following examples show 3H and MJSTG1 before commissioning.

| Discovery field | Mi Air Purifier 3H | Mi Robot Vacuum-Mop Essential |
|---|---|---|
| BLE Complete Local Name in the scan response | `Mi Air Purifier 3H-0123` | `Mi Robot Vacuum-Mop Essential` |
| Short GAP name | `Mi AP-0123` | `Mi Robot-0123` |
| Commissionable `_matterc._udp` TXT | Same complete name in `DN`, `DT=45` | Same complete name in `DN`, `DT=116` |

The example suffix `0123` represents the public, four-digit setup discriminator.
It stays the same while the factory record is retained. Two units can have
the same discriminator. The full robot name already fills the 31-byte BLE
scan response. The primary advertisement carries the Matter service data.

After pairing, ProductName identifies the model. The owner chooses the label.
The operational service `_matter._tcp` retains its Matter identifiers.
Apple Home and Settings can each display their own name. The [radio and DNS-SD checks](../sim/e2e/emu/discovery.py)
verify the advertised fields independently of the phone's UI.

## Where to make changes

The [common entry point](../main/app_main.c) initializes NVS, the event loop
and SNTP. Each build links one implementation of the [product hooks](../components/platform/application.h).
The [purifier](../products/zhimi.airpurifier.mb3/application.c) and
[robot](../products/mijia.vacuum.v2/application.c) adapters handle the one-second
tick and 20 ms service poll.

- [Platform sources](../main/platform_sources.cmake) list the shared transport, storage,
  factory record and broker code once. Existing modules under `main/` retain their paths
  for the host tests, release tooling and SDK integration. Target selection takes place
  in [purifier CMake](../main/CMakeLists.txt), [RVC CMake](../robot/main/CMakeLists.txt) and
  [the model profile](../main/miot_product.h).
- [The shared RPC envelope](../components/xiaomi/onboarding_rpc.h) handles the owner read
  only for a LAN peer after the existing transport authenticates the request. The
  common factory provider generates the record. Reading it leaves it unchanged. The
  Matter basic commissioning window and owner retrieval are separate operations.
- [RVC build profiles](../robot/README.md) reuse the 3H service planner, the commissioning
  and BLE memory policy, and optionally the Cloud worker and ESP update transport.
  Each product owns the mapping between its MCU and the shared services. Only the
  3H sends panel progress to its MCU.
- The [3H service 91](MIIO_EXTENSIONS.md) can display commissioning information on
  a compatible STM32 panel. The robot's LAN path is independent of this service.
- A new profile supplies its own product hooks, endpoint bindings, MIoT rules and
  allowed RPC methods. It selects only the transports and components it uses.
  Keep external controller firmware and its board support in the Rust workspace.

## Local tests

The host RPC tests use only synthetic records. `bash tools/run-onboarding-rpc-tests.sh --sanitize`
exercises both dispatchers. See [RVC simulation](../sim/rvc/README.md) for the virtual MCU
and [the robot profile](../robot/README.md) for commissioning limits. The virtual AP
and existing enrollment fixtures cannot establish phone onboarding after a factory reset.

## External controller

The `IoT-Liberator/Xiaomi-STM32-Embassy` checkout contains the complete controller
workspace, its simulation scenarios, the stock bootloader model and the
stand-in. Use that checkout for paths beginning with
`mcu/`, `sim/stock-bootloader/` and `sim/standin/`.

| Workflow in the ESP repository | MCU checkout | Firmware exercised |
|---|---|---|
| [cortexsim-e2e](../.github/workflows/cortexsim-e2e.yml) | [Pinned source](../mcu-revision.txt) | Host build of the 3H sender with the controller in CortexSim |
| [cortexsim-emu](../.github/workflows/cortexsim-emu.yml) | Same commit | Diagnostic image as a 3H, and the purifier image as each of the five models in esp-emu with the controller in CortexSim |
| Cooperative Auto in both CortexSim workflows | [Separate cooperative pin](../sim/cooperative/mcu-revision.txt) | [Scripted scenarios](../sim/cooperative/README.md) and [paired firmware](../sim/cortexsim/test_cooperative.py) on all five models |
| [rvc-emu](../.github/workflows/rvc-emu.yml) | None | MJSTG1 images with the Python Amicro model or an isolated peer |

The purifier build embeds the public key for checking signed MCU images.
[CortexSim](../sim/cortexsim/README.md) is pinned by [cortexsim-revision.txt](../cortexsim-revision.txt).
Neither the MJSTG1 build nor its simulation downloads a companion MCU image.

### Local setup

Keep the repositories side by side or set `MCU_ROOT` to an independent checkout.
Use the revision in [mcu-revision.txt](../mcu-revision.txt) for the base harness.
Prepare the [cooperative images](../sim/cooperative/README.md) in a separate
checkout. Restore `MCU_ROOT` to the base checkout for the [paired tests](COOPERATIVE_RESOURCES.md#two-firmware-images-on-the-simulated-uart). A firmware binary on
its own is insufficient. The stand-in tests also read
`mcu/boards/board-3h/src/boot_attempt.rs`. See [the launchers](../sim/cortexsim/README.md).

### Actions setup

The workflows use GitHub-hosted Ubuntu runners. Both purifier jobs check out
the public [STM32 sources](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy)
under `.mcu` at the commit in [mcu-revision.txt](../mcu-revision.txt).
Publish the controller change first, then update that pin in the ESP32 repository.
The STM32 repository also runs its own Rust and CortexSim workflows.

Use manual dispatch or the `final-validation` label on a matching pull
request for the esp-emu jobs. The robot simulator needs only this repository.
