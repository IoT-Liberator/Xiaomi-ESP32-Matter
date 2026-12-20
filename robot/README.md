# Mi Robot Vacuum-Mop Essential as a Matter RVC

The **MJSTG1 FULL** release runs on the ESP32 Wi-Fi module of the
`mijia.vacuum.v2`. The Amicro controller runs the motors, docking logic
and sensors. The two processors communicate over UART1 at 115200 8N1
on GPIO17 TX and GPIO16 RX (board labels TX2/RX2).

[Choose an update package](docs/RVC_OTA.md#first-installation-and-later-updates) ·
[Xiaomi Home setup](docs/SOFTAP.md#xiaomi-home-setup) ·
[Matter controls](docs/RVC_MAPPING.md#coverage-by-interface) ·
[miIO LAN and Cloud](docs/MIOT_RPC.md)

## What is available in Matter

| Task | Where to find it |
| --- | --- |
| Start Auto, Edge or Spot cleaning, or request Idle | RVC Run Mode |
| Pick Quiet, Standard, Medium or Max suction | RVC Clean Mode. The supported modes include the Mop tag while the mop is fitted. Change suction before starting a task. |
| Pause, resume or request a return to the dock | RVC Operational State. Check the subsequent state to confirm the robot acted. |
| Check cleaning, charging, docking and fault state | RVC Operational State, with error and task completion events |
| Read battery percentage, charge level and charging state | Power Source |
| Locate the robot by sound | Identify |
| Manage local miIO access with an existing Matter administrator | [Project-specific cluster on endpoint 1](../docs/MIIO_LAN_TOKEN_MATTER.md) |

A controller may display fewer controls than the firmware provides. For
example, a single Vacuum tile can represent several suction levels. The
[endpoint guide](docs/RVC_MAPPING.md) lists the exact modes and commands.

The **FULL build** also offers water level, consumable
counters and resets, cleaning totals, alarm, volume, language, Do Not
Disturb and direction commands through [MIoT RPC](docs/MIOT_RPC.md) only.
The robot has no Matter Service Area cluster, room selector, map,
cleaning history, countdown or phase list. It does not update the Amicro firmware.

## Assembled robot

On an assembled MJSTG1, earlier FULL firmware retained both Apple Home
and Xiaomi Home associations. Apple Home triggered the audible locator,
started cleaning and paused it. Xiaomi Home reported a return to Sweeping. A signed
LAN update also completed. An earlier 0.9.1 candidate returned to Matter
after a one-boot backup.

**Validation limits.** The [Amicro simulator](../sim/rvc/README.md)
exercises the full sequence through SeekingCharger, Charging and Docked.
Automatic docking on a physical robot remains unverified. Amicro's
[charging fault](docs/RVC_MAPPING.md#errors) does not identify a cause.
The 0.9.2 startup simulation checks the endpoint, BLE and Wi-Fi setup.
An invocation of the new administrator command through a real controller
and a physical trial of the release build remain unverified.

## Discovery before pairing

The BLE scan response advertises `Mi Robot Vacuum-Mop Essential`. The primary
advertisement carries the Matter service data. The shorter GAP name uses
`Mi Robot-` followed by the discriminator. On IP the commissionable DNS-SD
record carries the full name in `DN` and device type `DT=116`. After pairing,
Basic Information exposes the model in ProductName. NodeLabel belongs to
the owner. A controller can choose its own display name and icon.

The [FULL startup test](../sim/rvc/README.md#full-startup-with-ble-and-xiaomi-home-softap)
checks the firmware's advertised data. For the BLE and DNS-SD fields
shared across builds see [device names](../docs/PRODUCTS.md#release-version-and-device-names).

### Clock and Xiaomi Cloud

The MJSTG1 waits for [SNTP](../docs/TIME_SYNC.md) to set the clock once
per boot before starting Xiaomi Cloud. The station can use a DHCP time
server or a configured fallback. A Matter clock alone cannot start the
Cloud session. A saved Wi-Fi profile and an IP address establish local
connectivity. Check availability in Xiaomi Home separately.

## Product selection

The stock flash layout has two 1,441,792-byte application slots. Both the
release and the default developer build use the persistent Wi-Fi broker
and Matter controls. The default developer build enables read-only MIoT
access. The [FULL build script](../tools/build-rvc-release.sh) enables
MIoT control, numeric diagnostics, Xiaomi Cloud, owner SoftAP and signed
ESP32 OTA. It keeps both bench options and the synthetic AP disabled.

| Option | Effect |
|---|---|
| `RVC_UART_DIAGNOSTICS=ON` | Adds numeric serial and authenticated local observations |
| `RVC_MIOT_CONTROL=ON` | Enables SET and ACTION handling on enabled MIoT transports |
| `RVC_XIAOMI_CLOUD=ON` with `sdkconfig.cloud` | Uses the enrolled account, shared service planner, clock and Cloud transport |
| [`sdkconfig.ota`](docs/RVC_OTA.md) | Adds signed ESP32 app updates, health confirmation and rollback |
| [`RVC_SOFTAP_OWNER=ON`](docs/SOFTAP.md#xiaomi-home-setup) with [`sdkconfig.softap-owner`](sdkconfig.softap-owner) | Xiaomi Home hotspot on an unconfigured device in the FULL profile |
| [`RVC_SOFTAP_UDP_PROVIDER`](docs/SOFTAP.md) | Build the AP transport and miIO setup session with a supplied pairing provider |
| `RVC_SOFTAP_LAB=ON` with `sdkconfig.softap-lab` | Synthetic AP in esp-emu only |
| `RVC_BENCH_AMICRO=ON` | [Onboard synthetic peer](docs/BENCH_DIAGNOSTICS.md#onboard-amicro) in place of UART1. Bench only |
| `RVC_BENCH_J1=ON` | Isolated station fixture without the Xiaomi services or OTA |

With a saved fabric, the broker can return Bluetooth controller memory to
the heap. During Matter commissioning the shared policy suspends LAN and Cloud
while the fail-safe is armed. Start a new miIO conversation with HELLO after
commissioning. The station journal keeps the router and enrollment together.

After a factory reset, the [SoftAP transport](docs/SOFTAP.md) can hand a
validated configuration to the broker. The broker commits the network and
owner once the station has an address. The default developer build omits
the setup listener. The UID form of `miIO.config_router` reuses the 3H miIO codec.
The Xiaomi Home profile starts an open hotspot automatically on an eligible
empty profile. The emulator's synthetic provider is a separate build option.

When the last committed fabric is removed and no independent local or
Xiaomi access remains, the [broker clears Wi-Fi](docs/SOFTAP.md#removing-the-last-matter-fabric)
and restarts the ESP32 for setup. A Xiaomi enrollment or independently
usable LAN credential keeps the station available even when Cloud is offline.

## Shared implementation

The root build defaults to 3H. The robot target defines `MIOT_PRODUCT_MJSTG1=1` for the
whole component. [miot_product.h](../main/miot_product.h) selects the model and the
unsolicited MCU version query policy. The RVC starts the shared MIIO engine without
the purifier AQI heartbeat. Both firmware projects also share the storage map, SNTP
component, NVS fix and [Wi-Fi transaction core](../main/wifi_broker.cpp).

### Isolated bench build only

With `-DRVC_BENCH_J1=ON`, J1 can provide a station configuration while there is no
saved station, fabric or active commissioning session. This physical development
interface uses an unencrypted local serial frame. The RVC stages the station under
the CHIP lock using [a volatile broker](main/rvc_station.h), checks driver readback,
then waits for association and a current STA address. Only the authenticated Matter
completion path saves the existing `rvc-sta-v1` record. A reboot before completion
discards staging. A failure between SDK fabric persistence and the final station
write can still leave different durable states. This bench variant omits the LAN service, stock-data
import, persistent broker journal and Xiaomi account services.

### UART diagnostics and station migration

The [bench guide](docs/BENCH_DIAGNOSTICS.md) covers the optional numeric UART
reader, the distinction between the two serial ports and migration from
a saved station profile. [Task watchdogs](docs/TASK_WATCHDOG.md) monitor
the UART worker, IDLE0, the robot application and the Matter event loop.

## Build and tests

From the repository root, activate the [pinned SDK environment](../docs/BUILDING.md)
and set `OTA_SIGNING_KEY` to the path of your ESP32 signing key. Build the
signed FULL profile with the version in the root CMake file.

```sh
python3 -B tools/release-version.py --defaults
bash tools/build-rvc-release.sh v0.9.2
```

The script verifies the image and exports the signed application, Matter OTA
file and verification report to `build-rvc-release/`. The release workflow
also adds the Xiaomi CRC package. For the default developer and isolated J1
builds, use separate build directories. Run the tests from the same root.

```sh
bash robot/tests/run.sh
bash robot/tests/run-ota.sh
bash robot/tests/run-softap.sh
bash robot/tests/run-bench-peer.sh
bash tools/run-rvc-miot-tests.sh --sanitize
python3 -B -m unittest discover -s sim/rvc -v
bash tools/run-wifi-broker-tests.sh --sanitize
bash tools/run-onboarding-rpc-tests.sh --sanitize
(cd robot && idf.py -B build -DRVC_BENCH_J1=OFF build)
(cd robot && idf.py -B build-j1 -DRVC_BENCH_J1=ON build)
```

See [sim/rvc](../sim/rvc/README.md) for the esp-emu scenarios including synthetic J1.
The host tests exercise broker recovery with synthetic events and the UDP transport
with real loopback sockets. Both use a synthetic provider.
