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
| [Cooperative Auto](COOPERATIVE_AUTO.md#validation-and-qualification) | [Scripted CHIP callbacks](../tools/run-binding-tests.sh), [actual CHIP Base64](../tools/run-chip-codec-tests.sh), [five controller images and two-purifier scenarios](../sim/cooperative/README.md) | Live CASE and ACL enforcement, negotiated heartbeat, battery use and physical sample identity |
| [Purifier endpoint contract](MATTER_ENDPOINTS.md#reproducing-the-regression) | Compiled endpoint IDs and [CHIP descriptor readback](../sim/purifiers/descriptor_probe/README.md) across five profiles and boot modes | Fabric access, cached paths and controller grouping |
| [ESP32 build](../.github/workflows/build.yml) | Pinned SDK, NVS integration, linked components, size, configuration and artifact verification | Startup on the target board, retained data and recovery after a real interruption |
| [3H sender on CortexSim](../.github/workflows/cortexsim-e2e.yml) | Host-side sender, MCU firmware, bootloader model and transfer behavior | ESP32 scheduling, board wiring and electrical resets |
| [Purifier firmware emulation](../.github/workflows/cortexsim-emu.yml) | ESP32 image in esp-emu with the controller in [CortexSim](../sim/cortexsim/README.md) for 3H, plus scripted and paired controller tests for Elite, 4, 4 Pro and Smartmi | Physical controller compatibility, motor response, display and sensor accuracy |
| [Robot firmware emulation](../.github/workflows/rvc-emu.yml) | MJSTG1 builds, Amicro simulation, MIoT, SoftAP, UART and BLE scenarios | Real movement, docking, phone onboarding and radio performance |
| [Release workflow](../.github/workflows/release.yml) | Version-tagged builds, signing, packaging and verification | Installation and post-update behavior of the exact downloaded files |

The esp-emu workflows run on manual dispatch or for qualifying pull
requests with the `final-validation` label. The [3H end-to-end harness](../sim/cortexsim/README.md)
uses the MCU revision in [mcu-revision.txt](../mcu-revision.txt). Its verbose
single-slot image differs from the normal OTA build. The [four additional
purifier profiles](../sim/purifiers/README.md) include simulator images and
ESP32 OTA candidates. Their MCU transfer files target simulation. See the
[MJSTG1 harness](../sim/rvc/README.md) for the robot's separate lab profiles.

## Operating Profiles

With the pinned CHIP checkout in `THREEH_CHIP_SDK` or the SDK environment
active, run `bash tools/run-operating-tests.sh --sanitize`. The [host suite](../tools/run-host-tests.sh)
also invokes it when either SDK variable is present. It feeds valid and
invalid commands through the [production decoder](../main/operating_commands.h)
and round-trips the encoded structures. The [setup vectors](../tests/fixtures/operating_profiles_commands.tsv)
are portable across mobile platforms. The [descriptor probe](../sim/purifiers/descriptor_probe/README.md)
checks the running CHIP server. Neither host tests nor local provider
invocations establish a real CASE session.

## Reproduce the host checks

From the repository root with the [build prerequisites](BUILDING.md) installed,
the main build workflow runs the following checks.

```sh
./tools/lint.sh
CC=clang CXX=clang++ ./tools/run-host-tests.sh --sanitize --coverage
```

For focused runs use the corresponding script.

```sh
bash tools/run-binding-tests.sh --sanitize
bash tools/run-chip-codec-tests.sh "$ESP_MATTER_PATH/connectedhomeip/connectedhomeip"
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

| Context | Version | Meaning |
| --- | --- | --- |
| [Published download](OTA.md#092-downloads) | ESP32 0.9.2 / 9002 | Separate images for the five purifiers. The historical 3H release pair used MCU 0.9.1. |
| [Source defaults](../CMakeLists.txt) | ESP32 0.9.4 / 9004 | Run `python3 -B tools/release-version.py --defaults` from the repository root. The [experimental selectors and current Operating Profiles](MATTER_ENDPOINTS.md) share this version. Record the layout with each result. |
| [Earlier Operating Profiles test build](MATTER_ENDPOINTS.md) | ESP32 0.9.5 / 9005 | Historical version overrides for the [descriptor probe](../sim/purifiers/descriptor_probe/README.md) and [resource comparison](COOPERATIVE_RESOURCES.md#binding-and-profile-readback-on-9005). |
| [Automatic controller update](MCU_UPDATE.md#by-itself) | MCU 0.9.4 | [Target version](../mcu-release.txt) for a signed image matching the detected purifier. |

The [base MCU simulation pin](../mcu-revision.txt) and the [cooperative simulation pin](../sim/cooperative/mcu-revision.txt)
select source revisions for tests. Use Descriptor to identify the installed
[endpoint layout](MATTER_ENDPOINTS.md). See [products](PRODUCTS.md) for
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
