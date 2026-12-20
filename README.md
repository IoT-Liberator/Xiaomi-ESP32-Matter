# Xiaomi ESP32 Matter

Control a **Mi Air Purifier 3H** or a **Mi Robot Vacuum-Mop Essential** from a Matter controller on your home network. Each model gets its own ESP32 firmware. Both share the same Wi-Fi setup, Matter commissioning and Xiaomi integration code.

[![License](https://img.shields.io/badge/license-Apache%202.0-blue)](LICENSE)
[![Sponsor](https://img.shields.io/badge/Sponsor-d3vi1-db61a2?logo=githubsponsors)](https://github.com/sponsors/d3vi1)

## Choose your device

[Download v0.9.1](https://github.com/IoT-Liberator/Xiaomi-ESP32-Matter/releases/tag/v0.9.1) · [Choose an OTA package by model and installed firmware](docs/OTA.md#091-downloads)

| Device | ESP32 application | Hardware controller |
| --- | --- | --- |
| [Mi Air Purifier 3H](docs/BUILDING.md) · `zhimi.airpurifier.mb3` | `airpurifier_3h_matter` in the repository root | Original STM32 firmware or [Xiaomi STM32 Embassy](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy) |
| [Mi Robot Vacuum-Mop Essential](robot/README.md) · MJSTG1 · `mijia.vacuum.v2` | `robot_rvc_matter` in [robot/](robot/) | Original Amicro firmware |

Match both the model and the processor before installing an image. The two ESP32 applications are not interchangeable. The robot build leaves the Amicro controller in charge of motion, docking and charging.

### One-boot Matter backup

On 0.9.1, the owner can request a [signed XDUMPER maintenance boot](docs/OTA.md#one-boot-matter-backup)
over the authenticated local network. **The installation overwrites the inactive
slot**, including any original Xiaomi firmware still in it. The companion copies
the previous Matter application into that slot before backing up the complete SPI
flash and readable eFuse registers. The device returns to Matter on restart.

### Air Purifier 3H

Set fan speed and mode, follow PM2.5, air quality, temperature, humidity and filter life, and configure [automatic fan curves](docs/AUTO_CURVE.md). The [Matter feature guide](docs/MATTER_FEATURES.md) lists the endpoints. A compatible STM32 build adds panel features such as displaying the pairing QR code.

[Build the purifier firmware](docs/BUILDING.md) · [Commissioning and recovery](docs/LIFECYCLE_RECOVERY.md) · [STM32 update flow](docs/MCU_UPDATE.md)

### Purifier candidates for 0.9.1

Each of the four additional purifiers has a separate ESP32 application. Use the
[Xiaomi or Matter package](docs/OTA.md#091-downloads) for the exact model.
Hardware compatibility remains unconfirmed for these four ESP32 builds.
They leave the attached controller firmware in place. The matching STM32/GD32
images in `mcu-simulator-0.9.1.zip` are for [Renode](sim/purifiers/README.md) only.

| Purifier | Model | Build selector |
| --- | --- | --- |
| Xiaomi Smart Air Purifier Elite | `zhimi.airp.meb1` | `meb1` |
| Xiaomi Smart Air Purifier 4 | `zhimi.airp.mb5` | `mb5` |
| Xiaomi Smart Air Purifier 4 Pro | `zhimi.airp.vb4` | `vb4` |
| Smartmi Air Purifier | `zhimi.airpurifier.za1` | `za1` |

[Build a simulator image](docs/BUILDING.md#purifier-simulator-builds) · [Run the ESP32 and STM32 together](sim/purifiers/README.md) · [Compare profiles](docs/PRODUCTS.md#purifier-profiles)

### Robot Vacuum-Mop Essential

Start, pause and resume cleaning, select suction power, locate the robot and request a return to the dock. The [RVC mapping](robot/docs/RVC_MAPPING.md) explains how cleaning mode, suction and route settings differ. The FULL build supports Xiaomi Home setup through the robot's hotspot and Matter pairing over BLE.

On one MJSTG1 we verified Apple Home and Xiaomi Home commissioning, audible identification, cleaning, pause and resume. A signed ESP32 update from 0.8.1 to 0.8.2 over the local network booted successfully. The test unit also reported a charging fault. [The hardware notes](robot/README.md#assembled-robot) distinguish these observations from the simulated docking tests.

[Build the robot firmware](robot/README.md#build-and-tests) · [Xiaomi Home setup](robot/docs/SOFTAP.md#xiaomi-home-setup) · [Task watchdogs](robot/docs/TASK_WATCHDOG.md)

## Before installing

- **Community firmware.** The builds use development attestation. Your Matter controller may warn that the accessory is uncertified. Controller support for robot vacuums varies.
- **Local control.** Matter operates on the local network. You can keep an existing Xiaomi Home enrollment with the appropriate profile. See [coexistence](docs/MIIO_COEXISTENCE.md) and [commissioning data](docs/FACTORY_DATA.md).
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

The two profiles share [one application entry point](main/app_main.c). The [product guide](docs/PRODUCTS.md) shows where their behavior diverges.

| Simulation | What runs | Controller sources |
| --- | --- | --- |
| [3H](sim/e2e/README.md) | ESP32 firmware in esp-emu and STM32 firmware in Renode | [Pinned STM32 commit](mcu-revision.txt) |
| [Four additional purifiers](sim/purifiers/README.md) | ESP32 in esp-emu with a Python peer and with the matching controller in Renode | [Pinned STM32 commit](mcu-revision.txt) |
| [Robot](sim/rvc/README.md) | ESP32 firmware in esp-emu and a Python model of the Amicro serial peer | Included here |

For the purifier simulation, clone the repositories side by side and select the tested controller revision.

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
