# Mi Robot Vacuum-Mop Essential as a Matter RVC

The development build targets the Wi-Fi board of the MJSTG1 (`mijia.vacuum.v2`). The main
MCU retains control of motion, docking and sensors. The serial link runs at 115200 8N1 on
GPIO17 TX and GPIO16 RX (ESP-IDF UART1, board labels TX2/RX2). The build uses the original
two application slots and Matter storage in the coredump partition.

The robot and purifier share the [repository release version](../docs/PRODUCTS.md#release-version-and-device-names).
The 0.1.x labels below identify earlier bench builds. Leave both version
overrides unset when building the current release in a fresh directory.

## Unified ESP32 profile (B9 diagnostic format)

- [The RVC mapping](docs/RVC_MAPPING.md) projects eight reported values into Matter.
  [The MIoT profile](main/rvc_spec.c) describes all 31 properties, nine actions and
  four events in instance v1. The four local identity fields stay off the MCU bus.
  The event handler checks shape and acknowledges valid reports. It does not publish
  maps, logs or cleaning history.
- Run mode selection waits for a successful setting reply before scheduling Start.
  Stop can cancel pending work, including the gap after Start was acknowledged.
  The synchronous Matter response still represents admission to the local queue.
  Check the subsequent state to learn whether the MCU carried out the request.
- Both variants create a Matter commissioning record per device before enabling
  Wi-Fi and use development attestation. The standard build shares the 3H
  broker, persistent journal and authenticated miIO LAN transport. Its
  [RPC adapter](../products/mijia.vacuum.v2/lan_rpc.cpp) supports MIoT property
  reads and the owner's [Matter onboarding read](../docs/MIIO_LAN.md#matter-onboarding-payload-matterget_onboarding).
  Reading the payload requires an existing LAN enrollment and network connection.
  It leaves the commissioning window unchanged. No pairing code goes to the MCU.
- The optional signed profile uses the common ESP32 updater and robot-specific
  trial health. No robot profile includes MCU updates, AutoCurve or service 91.
- [Task watchdogs](docs/TASK_WATCHDOG.md) monitor UART and IDLE0 for 10 s
  and the robot and Matter event loops for 60 s. J1 reports retained evidence
  on the next boot.
- The [shared emulator](../sim/rvc/README.md) runs with a synthetic MCU.
  The original Amicro remained in place for the physical trial below.

## Assembled robot

A local FULL 0.8.1 build on one MJSTG1 retained both associations after
installation. Xiaomi Home reported a confirmed boot and 99% battery with
charging active. Two MIoT batches returned success for all 23 readable MCU
properties in the [v1 profile](main/rvc_spec.c). Some reads can use the
[shared cache](docs/MIOT_RPC.md#freshness-and-failure-handling).

The owner heard the locate sound and confirmed physical start and pause
from Apple Home. Xiaomi Home reported Sweeping → Paused → Sweeping and
maximum suction. The phone offered Vacuum. The robot reported MIoT
`2.4=3` during motion. The [two mode selectors](docs/RVC_MAPPING.md#clean-modes)
serve different purposes. No command trace was available to attribute
the selected route to the controller.

**Unresolved shutdown.** The unit went dark during this run. The last
successful sample showed 96% battery, fault 0 and charging inactive.
The owner reported a startup announcement and charging after manually
placing the unit on its dock. The sample predates the shutdown. It cannot
establish the supply voltage, an MCU watchdog expiry or a clean completion.
Automatic return to the dock remains unverified.

After the unit returned to its dock, battery reports dropped to single digits
and the MCU reported a charging error (10). The owner then installed the
signed FULL 0.8.2 application over authenticated LAN. Both LAN and Xiaomi
Home confirmed the new version. UART traffic resumed after the ESP32 software
restart. The original Amicro still reported the charging fault. The readings
alone cannot establish battery capacity or the cause of the earlier shutdown.

## Discovery before pairing

The MJSTG1 advertises `Mi Robot Vacuum-Mop Essential` as its Complete Local
Name in the BLE scan response. The 29 ASCII bytes and the two-byte AD header
fill the 31-byte response. The primary advertisement retains the Matter
service data. The shorter GAP name uses `Mi Robot-` and the discriminator.

When reachable over IP, the commissionable DNS-SD record includes the same
name in `DN` and Robotic Vacuum Cleaner (`DT=116`). The robot build selects
[its CHIP configuration](main/rvc_discovery.h) through
[sdkconfig.defaults](sdkconfig.defaults). Reconfigure in a fresh build
directory when switching from an older sdkconfig. Use the same factory QR.

After commissioning, Basic Information exposes the model as ProductName.
NodeLabel is left to the owner. Endpoint 1 still reports 0x0074. A controller
can display its own label and icon before commissioning. The observed name
in a Bluetooth scan alone cannot predict the presentation in Apple Home.

On an isolated 0.1.13 Wi-Fi board, CoreBluetooth on macOS received the full
name together with the Matter service. The iPhone still displayed “Matter
Accessory” and a generic icon in Home before pairing, even after a phone
restart. The [FULL startup test](../sim/rvc/README.md#full-startup-with-ble-and-xiaomi-home-softap)
checks the firmware's advertised data independently of this presentation.

### What the owner saw in Apple Home and iOS Settings

During a direct BLE setup from a blank profile on 0.1.13, Home showed the
robot icon at room selection but suggested “Matter Accessory” at the naming
step. On two subsequent joins after Xiaomi Home had configured Wi-Fi, Home
suggested “Mi Robot Vacuum-Mop Essential”. This test did not isolate DNS-SD
from the phone's earlier pairing history. Removing the last Matter fabric
kept the Xiaomi connection active. Reopening commissioning on this build
required a normal restart. Both services were online after the final restart.

On 0.1.14 after Xiaomi Home setup and before Apple pairing, CoreBluetooth
on macOS received the complete model name with the Matter service. Over
Wi-Fi the commissionable service contained `DN=Mi Robot Vacuum-Mop Essential`
and `DT=116`. The owner then saw the same full name in both Apple Home and
Settings → General → Matter Accessories without editing it. The iPhone had
previously paired with this device. The result does not isolate iOS caching
or establish which transport supplied the name.

### Clock and Xiaomi Cloud

From 0.1.14 the MJSTG1 waits for [SNTP](../docs/TIME_SYNC.md) to set the
clock once per boot before starting Xiaomi Cloud. The station can use a
DHCP time server or a configured fallback. A Matter clock alone cannot start
the Xiaomi Cloud session. A saved Wi-Fi profile and an IP address establish
local connectivity only. Check availability in Xiaomi Home separately.

On a 0.1.13 bench run, the phone timed out after setup. The first
observation of Xiaomi Cloud online came 324 seconds after IPv4, in the
second SNTP window. This does not identify which SNTP request was missed.
With a saved station on the same board, a 0.1.14 diagnostic build observed
a synchronized clock 5.571 s after IPv4 and Xiaomi Cloud online at 6.731 s.
Both fabrics persisted.

With an empty profile on the same board, a new iPhone setup over the open
Xiaomi hotspot on 0.1.14 reached a valid SNTP clock 5.038 s after IPv4.
The first online sample followed at 7.381 s. The owner completed setup
in Xiaomi Home without a timeout. These intervals are measured at the
UART logger and include sampling delay.

## Product selection

The stock flash layout has two 1,441,792-byte application slots. The standard
build has a read-only [MIoT dispatcher](docs/MIOT_RPC.md). Matter can still
control the RVC. Enable these features independently in a fresh build directory.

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
owner once the station has an address. The default firmware has no setup
listener. The UID form of `miIO.config_router` reuses the 3H miIO codec.
The Xiaomi Home profile starts an open hotspot automatically on an eligible
empty profile. The emulator's synthetic provider is a separate build option.

When the last Matter administrator removes a Matter-only robot, the
[broker clears Wi-Fi](docs/SOFTAP.md#removing-the-last-matter-fabric)
and restarts the ESP32 for setup. A Xiaomi enrollment or usable LAN
credential keeps the station available even when the Cloud is offline.

## Shared implementation

The default profile is 3H. The robot target defines `MIOT_PRODUCT_MJSTG1=1` for the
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
reader, the distinction between the two serial ports and the first boot after
a commissioned B6 image. Diagnostics are disabled by default.

## Build and tests

Use the repository's pinned SDK pair and a source path accepted by the SDK.
After activating the SDK environment, run these commands from the repository root.

```sh
bash robot/tests/run.sh
bash robot/tests/run-ota.sh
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
