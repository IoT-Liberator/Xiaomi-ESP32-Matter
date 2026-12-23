# Firmware validation

For implemented commands, attributes and omissions see [purifier Matter
features](MATTER_FEATURES.md) and [MJSTG1 Matter controls](../robot/docs/RVC_MAPPING.md).
This page describes how to verify those features. A workflow definition
identifies the tests it runs. The result belongs to a particular commit,
build configuration and set of artifacts.

## What each check covers

| Check | What it exercises | What still requires an appliance or controller |
| --- | --- | --- |
| [Host tests](../tools/run-host-tests.sh) | UART parsing and recovery, property mapping, automation, storage, onboarding, Wi-Fi broker, OTA decisions and image tooling | Actual UART timing, radio coexistence and controller UI |
| [ESP32 build](../.github/workflows/build.yml) | Pinned SDK, NVS integration, linked components, size, configuration and artifact verification | Startup on the target board, retained data and recovery after a real interruption |
| [3H sender and Renode](../.github/workflows/e2e-sim.yml) | Host-side sender, MCU firmware, bootloader model and transfer behavior | ESP32 scheduling, board wiring and electrical resets |
| [3H sender](../.github/workflows/cortexsim-e2e.yml) and [purifier firmware](../.github/workflows/cortexsim-emu.yml) on CortexSim | The scenarios of the 3H sender row above and of the paired tests below, with the controller in [CortexSim](../sim/cortexsim/README.md) | As for the Renode runs |
| [Purifier firmware emulation](../.github/workflows/e2e-emu.yml) | ESP32 image in esp-emu with Renode for 3H, plus scripted and paired controller tests for Elite, 4, 4 Pro and Smartmi | Physical controller compatibility, motor response, display and sensor accuracy |
| [Robot firmware emulation](../.github/workflows/rvc-emu.yml) | MJSTG1 builds, Amicro simulation, MIoT, SoftAP, UART and BLE scenarios | Real movement, docking, phone onboarding and radio performance |
| [Release workflow](../.github/workflows/release.yml) | Version-tagged builds, signing, packaging and verification | Installation and post-update behavior of the exact downloaded files |

The esp-emu workflows run on manual dispatch or for qualifying pull
requests with the `final-validation` label. The [3H end-to-end harness](../sim/e2e/README.md)
uses the MCU revision in [mcu-revision.txt](../mcu-revision.txt). Its verbose
single-slot image differs from the normal OTA build. The [four additional
purifier profiles](../sim/purifiers/README.md) include simulator images and
ESP32 OTA candidates. Their MCU transfer files target simulation. See the
[MJSTG1 harness](../sim/rvc/README.md) for the robot's separate lab profiles.

## Reproduce the host checks

From the repository root with the [build prerequisites](BUILDING.md) installed,
the main build workflow runs the following checks.

```sh
./tools/lint.sh
CC=clang CXX=clang++ ./tools/run-host-tests.sh --sanitize --coverage
```

For focused runs use the corresponding script.

```sh
bash tools/run-purifier-wire-tests.sh --sanitize
bash tools/run-rvc-miot-tests.sh --sanitize
bash tools/run-onboarding-rpc-tests.sh --sanitize
bash tools/run-wifi-broker-tests.sh --sanitize
```

For the [Matter LAN command](MIIO_LAN_TOKEN_MATTER.md), `PrimaryLanProvision`
in the [broker tests](../tests/wifi_broker_test.cpp) checks initial
persistence, an idempotent repeat, refusal to replace the saved value,
reopening storage and a failed write. A test of this storage path alone
cannot establish timed CASE authorization through a phone or home controller.

## Images and versions

`python3 tools/release-version.py --defaults` prints the ESP32 release pair.
For 0.9.2 the Matter software version number is **9002**. The STM32/GD32
firmware has its own version, **0.9.1**. See [products](PRODUCTS.md) for
application names, [size budgets](SIZE_BUDGET.md) for the target layout
and [OTA](OTA.md) for the image checks. A build using temporary test keys
cannot establish that an installed release accepts an update.

## Physical evidence

Earlier 3H tests exercised Apple Home commissioning, miIO LAN, Xiaomi Cloud,
ESP32 updates and a [3H controller update and return](MCU_UPDATE.md).
The [3H hardware guide](HARDWARE_EVIDENCE_3H.md) describes the earlier
backup and return-to-Matter trials. Those runs predate 0.9.2. The
[hardware checklist](HIL_TESTING.md) covers the exact image, board and
controller combination under test.
