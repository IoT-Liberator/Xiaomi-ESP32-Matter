# ESP32 product profiles

Both hardware targets build ESP-IDF and ESP-Matter firmware for the Wi-Fi module. The
root project continues to produce `airpurifier_3h_matter`. The [robot project](../robot/README.md)
produces `robot_rvc_matter`. Both use the same [application entry](../main/app_main.c).
Each build links one implementation of the [product hooks](../components/platform/application.h).
The scheduler owns NVS initialization, the event loop, SNTP initialization, the one-second
tick and the 20 ms service poll. Product adapters preserve each product's startup sequence.

| Component | 3H | MJSTG1 |
|---|---|---|
| Product | [zhimi.airpurifier.mb3](../products/zhimi.airpurifier.mb3/application.c) | [mijia.vacuum.v2](../products/mijia.vacuum.v2/application.c) |
| MIoT | Purifier mapping, heartbeat, version query | RVC mapping, adaptive reads and sequenced actions |
| Wi-Fi | Persistent broker | Same broker by default, volatile J1 option for bench only |
| Matter | Purifier, sensors and curve profiles | One RVC endpoint |
| Authenticated miIO LAN | Existing 3H dispatcher | Owner onboarding and MIoT reads, optional writes, actions, diagnostics and ESP OTA |
| External MCU | STM32, optional extensions and sender | Stock Amicro over UART, no MCU update support |

## Purifier profiles

The root application builds one purifier profile at a time. The shared
[product adapter](../products/zhimi.airpurifier.mb3/application.c) uses
[model constants](../main/purifier_profile.h) and a [UART mapping](../main/purifier_wire.h).
Each simulator build has a distinct `airpurifier_<selector>_sim` application name.
Set `PURIFIER_VARIANT=candidate` to build `airpurifier_<selector>_matter`
for the four additional profiles. The candidate uses the same UART mapping.
The ESP32 reads back the controller's state after writes.

| Selector | Model | Favorite maximum | Manual | Scope |
| --- | --- | ---: | --- | --- |
| `mb3` | `zhimi.airpurifier.mb3` | 15 | Yes | Default 3H image |
| `meb1` | `zhimi.airp.meb1` | 15 | Yes | Simulation and untested hardware candidate |
| `mb5` | `zhimi.airp.mb5` | 12 | Yes | Simulation and untested hardware candidate |
| `vb4` | `zhimi.airp.vb4` | 12 | Yes | Simulation and untested hardware candidate |
| `za1` | `zhimi.airpurifier.za1` | 15 | No | Simulation and untested hardware candidate |

Only the 3H build includes AutoCurve and the STM32 update sender.
The [simulator tests](../sim/purifiers/README.md) combine the ESP32 application
with a scripted MIIO peer and the [pinned MCU source](../mcu-revision.txt).
They cannot establish board compatibility or calibrate sensors on a physical device.

## Release version and device names

Both applications use the release pair from the [root CMake file](../CMakeLists.txt).
Run `python3 tools/release-version.py --defaults` in the repository to print
the firmware version and its Matter software version number. The ESP32 application
descriptors remain distinct, `airpurifier_3h_matter` and `robot_rvc_matter`.
Each device needs its own signed image. An update within one product must
increase the version number. The separate Rust controller has its own version.

| Discovery field | Mi Air Purifier 3H | Mi Robot Vacuum-Mop Essential |
|---|---|---|
| BLE Complete Local Name in the scan response | `Mi Air Purifier 3H-0123` | `Mi Robot Vacuum-Mop Essential` |
| Short GAP name | `Mi 3H-0123` | `Mi Robot-0123` |
| Commissionable `_matterc._udp` TXT | Same complete name in `DN`, `DT=45` | Same complete name in `DN`, `DT=116` |

The example suffix `0123` represents the public, four-digit setup discriminator.
It stays the same while the factory record is retained. Two units can have
the same discriminator. The full robot name already fills the 31-byte BLE
scan response. The primary advertisement carries the Matter service data.

After pairing, ProductName identifies the model. The owner chooses the label.
The operational service `_matter._tcp` retains its Matter identifiers.
Apple Home and Settings can each display their own name. Test the two screens
separately from the [radio and DNS-SD checks](../sim/e2e/emu/discovery.py).

## Where to make changes

- [Platform sources](../main/platform_sources.cmake) list the shared transport, storage,
  factory record and broker code once. Existing modules under `main/` retain their paths
  for the host tests, release tooling and SDK integration. Target selection takes place
  in [3H CMake](../main/CMakeLists.txt), [RVC CMake](../robot/main/CMakeLists.txt) and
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

## Development evidence

The host RPC tests use only synthetic records. `bash tools/run-onboarding-rpc-tests.sh --sanitize`
exercises both dispatchers. See [RVC simulation](../sim/rvc/README.md) for the virtual MCU
and [the robot profile](../robot/README.md) for commissioning limits. The virtual AP
and existing enrollment fixtures cannot establish phone onboarding after a factory reset.

## External controller

`IoT-Liberator/Xiaomi-ESP32-Matter` builds the two ESP applications. The
`IoT-Liberator/Xiaomi-STM32-Embassy` checkout contains the complete controller
workspace, Renode models and suites, the stock bootloader model and the
stand-in. Earlier documentation uses paths relative to that checkout for
`mcu/`, `sim/renode/`, `sim/stock-bootloader/` and `sim/standin/`.

| Workflow in the ESP repository | MCU checkout | Firmware exercised |
|---|---|---|
| [e2e-sim](../.github/workflows/e2e-sim.yml) | [Pinned source](../mcu-revision.txt) | Host build of the 3H sender with Renode |
| [e2e-emu](../.github/workflows/e2e-emu.yml) | Same commit | Diagnostic 3H ESP32 image in esp-emu with Renode |
| [rvc-emu](../.github/workflows/rvc-emu.yml) | None | MJSTG1 images with the Python Amicro model or an isolated peer |

The ESP32 build uses the public MCU verification key for the 3H sender.
Neither the MJSTG1 build nor its simulation downloads a companion MCU image.
The application names stay stable across repository moves.

### Local setup

Keep the repositories side by side or set `MCU_ROOT` to an independent checkout.
Use the revision in [mcu-revision.txt](../mcu-revision.txt). A firmware binary on
its own is insufficient. The stand-in tests also read
`mcu/boards/board-3h/src/boot_attempt.rs`, and the ESP32 adapter imports
`sim/renode/tests/E2eUpdate.py`. See [the launchers](../sim/e2e/README.md).

### Actions setup

The workflows use GitHub-hosted Ubuntu runners. Both purifier jobs check out
the public [STM32 sources](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy)
under `.mcu` at the commit in [mcu-revision.txt](../mcu-revision.txt).
Publish the controller change first, then update that pin in the ESP32 repository.
The STM32 repository also runs its own Rust and Renode workflows.

Use manual dispatch or the `final-validation` label on a matching pull
request for the esp-emu jobs. The robot simulator needs only this repository.
