# Xiaomi ESP32 Matter

Bring five Xiaomi and Smartmi air purifiers and the Mi Robot Vacuum-Mop Essential into your Matter home. Control them locally over Wi-Fi. Each appliance has its own motor controller. The current source builds one ESP32 application for the five purifiers and another for the robot.

[![License](https://img.shields.io/badge/license-Apache%202.0-blue)](LICENSE)
[![Sponsor](https://img.shields.io/badge/Sponsor-d3vi1-db61a2?logo=githubsponsors)](https://github.com/sponsors/d3vi1)

**[Download 0.9.2](https://github.com/IoT-Liberator/Xiaomi-ESP32-Matter/releases/tag/v0.9.2)** · [Choose an OTA package](docs/OTA.md#092-downloads) · [Matter feature guide](docs/MATTER_FEATURES.md) · [All documentation](docs/README.md)

The 0.9.2 download uses separate purifier images. The features below describe the **current development source**, including [Operating Profiles in 0.9.4](docs/MATTER_ENDPOINTS.md).

**Before installing the development purifier image, preserve a separate copy of the original MCU firmware.** After at least 60 seconds of eligible operation, the ESP32 can [automatically install a matching signed controller image](docs/MCU_UPDATE.md#by-itself) over stock or older firmware without a backup. An ESP32 flash dump does not contain the running MCU application.

## What works in Matter?

| Device | Standard Matter controls and readings | Additional features |
| --- | --- | --- |
| All five purifiers | Power, fan speed, modes, air quality, PM2.5, temperature, humidity, filter life where reported, faults, estimated power and energy | A compatible app can set child lock, display brightness, buzzer and schedules through the vendor cluster. |
| All five, where the controller supplies them | PM1 and PM10 | The vendor cluster reports particle sensor type (46) and serial (44). [Operating Profiles](docs/OPERATING_PROFILES.md) configures [AutoCurve](docs/AUTO_CURVE.md) on EP1. Its effect depends on MCU support. A compatible panel can show the pairing QR code. |
| MJSTG1 | Start, pause, resume, return to dock, select route and suction, locate the robot, check faults, battery and charging | Water level, consumables, volume and Do Not Disturb are available over [miIO](robot/docs/MIOT_RPC.md). |

**Development firmware.** [Cooperative Auto](docs/COOPERATIVE_AUTO.md) lets a purifier use [bound sensors](docs/BINDING_SOURCES.md) on any shared, authorized Matter fabric. It needs a v1 controller. The local Air Quality Sensor now includes temperature and humidity. Review [changed endpoint IDs and AutoCurve defaults](docs/COOPERATIVE_AUTO.md#development-firmware-changes) before testing.

All six profiles support signed Matter updates. A Matter administrator can [set up Xiaomi LAN access](docs/MIIO_LAN_TOKEN_MATTER.md) on the existing fabric. This requires an app that supports the vendor command.

**[What remains to implement](docs/MATTER_FEATURES.md#what-remains-to-implement)** includes Matter filter reset on purifiers and room selection, maps and a task countdown on the robot. A controller may also omit controls the firmware already exposes. See the [endpoint list](docs/MATTER_FEATURES.md#standard-clusters) and [robot mapping](robot/docs/RVC_MAPPING.md).

## Choose your device

| Appliance | Xiaomi model | Build and setup |
| --- | --- | --- |
| Mi Air Purifier 3H | `zhimi.airpurifier.mb3` | [3H firmware](docs/BUILDING.md) · [Setup and recovery](docs/LIFECYCLE_RECOVERY.md) |
| Xiaomi Smart Air Purifier Elite | `zhimi.airp.meb1` | [Elite profile](docs/PRODUCTS.md#purifier-profiles) |
| Xiaomi Smart Air Purifier 4 | `zhimi.airp.mb5` | [4 profile](docs/PRODUCTS.md#purifier-profiles) |
| Xiaomi Smart Air Purifier 4 Pro | `zhimi.airp.vb4` | [4 Pro profile](docs/PRODUCTS.md#purifier-profiles) |
| Smartmi Air Purifier | `zhimi.airpurifier.za1` | [Smartmi profile](docs/PRODUCTS.md#purifier-profiles) |
| Mi Robot Vacuum-Mop Essential · MJSTG1 | `mijia.vacuum.v2` | [Robot firmware](robot/README.md) · [Xiaomi Home setup](robot/docs/SOFTAP.md#xiaomi-home-setup) |

**Hardware coverage.** Earlier firmware ran on 3H and MJSTG1 appliances. A 0.9.3 development build runs on [one 4 Pro](docs/PRODUCTS.md#4-pro-hardware-evidence). Elite, 4 and Smartmi have [simulator coverage](sim/purifiers/README.md) only. The exact 0.9.2 binaries still need device tests. The separate [Xiaomi STM32 Embassy project](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy) maintains the purifier controller firmware. The robot uses its original Amicro controller.

### One-boot Matter backup

An authenticated [XDUMPER maintenance boot](docs/OTA.md#one-boot-matter-backup) uses the companion from the same release. **It overwrites the inactive slot**, including any original Xiaomi application there. Preserve a factory backup first. On MJSTG1, [restoring OEM over LAN](robot/docs/RVC_OTA.md#replacing-or-restoring-the-oem-application) also requires a trusted signature for the exact OEM executable. XDUMPER restores the running Matter application into that slot before backing up the complete SPI flash and readable eFuse registers. The device returns to Matter on restart.

## Before installing

- **Community firmware.** The builds use development attestation. Your Matter controller may warn that the accessory is uncertified. Controller support for robot vacuums varies.
- **Local control.** Matter operates on the local network. You can keep an existing Xiaomi Home enrollment with the appropriate profile. See [coexistence](docs/MIIO_COEXISTENCE.md) and [commissioning data](docs/FACTORY_DATA.md).
- **Xiaomi LAN access through Matter.** An administrator of an existing Matter fabric can [retrieve the primary miIO token, or provision it once if absent](docs/MIIO_LAN_TOKEN_MATTER.md), without signing in to Xiaomi Cloud or adding a fabric. This grants access to the same LAN credential used by Xiaomi services.
- **Updates.** Keep a device-specific backup and your signing keys private. Pull request builds use temporary keys. Tagged releases use a retained signing key. A CI artifact cannot update a device that trusts a different key. Review the [storage map](docs/STORAGE_MAP.md), [boot checks](docs/BOOT_HEALTH.md) and [OTA guide](docs/OTA.md) before changing firmware.
- **Reset behavior varies.** On the 3H the stock and Embassy controllers interpret long button presses differently. Read the [reset guide](docs/LIFECYCLE_RECOVERY.md) before holding both buttons. A factory reset removes existing associations.

## Build and test

The [SDK manifest](sdk-versions.json) pins ESP-IDF and ESP-Matter. Start with the guide for your device above. To check the shared version and run host tests from a development environment with Clang, OpenSSL and cJSON installed, use

```sh
python3 tools/release-version.py --defaults
CC=clang CXX=clang++ bash tools/run-host-tests.sh --sanitize
bash robot/tests/run.sh
bash tools/run-rvc-miot-tests.sh --sanitize
```

The six profiles share [one application entry point](main/app_main.c). The [product guide](docs/PRODUCTS.md) shows where their behavior diverges.

| Simulation | What runs | Controller sources |
| --- | --- | --- |
| [3H](sim/cortexsim/README.md) | ESP32 firmware in esp-emu and STM32 firmware in CortexSim | [Pinned STM32 commit](mcu-revision.txt) |
| [Four additional purifiers](sim/purifiers/README.md) | ESP32 in esp-emu with a Python peer and with the matching controller in CortexSim | [Pinned STM32 commit](mcu-revision.txt) |
| [Cooperative Auto](sim/cooperative/README.md) | Five controller images with scripted sources and paired firmware tests | [Separate cooperative revision](sim/cooperative/mcu-revision.txt) |
| [Robot](sim/rvc/README.md) | ESP32 firmware in esp-emu and a Python model of the Amicro serial peer | Included here |

For the base purifier harness, clone the repositories side by side and select the tested controller revision. The [Cooperative Auto harness](sim/cooperative/README.md) uses its own checkout.

```sh
git clone https://github.com/IoT-Liberator/Xiaomi-ESP32-Matter.git
git clone https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy.git
cd Xiaomi-ESP32-Matter
git -C ../Xiaomi-STM32-Embassy checkout --detach "$(cat mcu-revision.txt)"
```

[Documentation index](docs/README.md) · [Developer guide](docs/DEVELOPER_GUIDE.md) · [Build decisions](docs/DECISIONS.md) · [Changelog](CHANGELOG.md)

## Contribute

When reporting an issue, include the model, firmware version, controller and steps to reproduce it. Remove identifiers, network details, pairing codes and credentials from logs. Never attach a flash dump. [Sponsor development](https://github.com/sponsors/d3vi1) to help fund test hardware.

## License

[Apache License 2.0](LICENSE). This independent project has no affiliation with or endorsement from Xiaomi. Xiaomi, Mi and Mi Home are trademarks of their respective owners.
