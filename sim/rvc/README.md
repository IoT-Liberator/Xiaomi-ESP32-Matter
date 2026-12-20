# MJSTG1 Amicro simulator

The [Python peer](amicro.py) models the Amicro end of the CR-delimited
UART link. It polls with `get_down` every 500 ms and reports property
changes after the ESP32 acknowledges the previous result. The firmware
uses the same MIoT action 2.a2 for Pause and a request to stop cleaning.
The [next reported state](../../robot/docs/RVC_MAPPING.md#operational-state)
distinguishes Paused from Stopped. In these tests the peer supplies it.

| Test | What it exercises |
| --- | --- |
| Offline demo and host tests | The planner and UART exchange with a simulated MCU |
| esp-emu with the Python peer | ESP32 boot and MCU traffic, including synthetic charging and docking |
| FULL startup | Matter discovery and Xiaomi setup hotspot behavior on virtual radios |
| SESSION | A separate test provider and a synthetic setup client in the guest |
| OTA A/B | Signed LAN downloads, confirmation and rollback with synthetic flash |

The simulated robot does not move. These tests do not establish physical
docking, phone onboarding, or successful control through a Matter fabric.
For the firmware's standard and vendor interfaces see [Matter coverage](../../robot/docs/RVC_MAPPING.md#coverage-by-interface).

Run from the root of the source tree. Python 3.11 and a C11 compiler are sufficient for the offline tests.

```sh
python3 -B -m sim.rvc --demo --idle
python3 -B -m sim.rvc --demo --idle --reject-mode
python3 -B -m unittest discover -s sim/rvc -v
CFLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer" \
  python3 -B -m unittest -v sim.rvc.test_host
```

The last command needs a compiler with the two sanitizer runtimes. Set `CC` to select the host compiler. The test binary uses the actual `robot/main` planner and link, the shared UART, MIOT protocol and lifecycle sources from `main`, and the `MIOT_PRODUCT_MJSTG1=1` profile. The host driver steps the clock and calls the same snapshot and advance functions as the firmware. It injects planner requests directly, without a Matter controller.

The round trip exercises Clean Mode, Edge, Pause, Resume, Go Home, battery conversion, task completion and Identify. The suite also covers a refused Edge SET, a late reply, replacement of queued work, Stop before and after each command, and the interval between a consumed Start ACK and the first Running report. The model check expects `mijia.vacuum.v2`, the initial unprovisioned network indicator and no unsolicited 3H traffic.

## Synthetic property coverage

| MIoT properties | Simulator behavior |
| --- | --- |
| 2.1, 2.2, 2.4–6, 3.1–2, 16.1 | The eight values in each notification. Mode, water level and fan level accept writes. |
| 9.1–5 | Read-only cleaning statistics, returned in raw units. Total area and time support unsigned 32-bit values. |
| 11.1–2, 14.1–2, 15.1–2 | Read-only filter and brush levels and remaining times, returned in raw units. |
| 4.1–2, 12.1–2 | Read/write alarm, volume (0–100), language (0–8) and DND. Boolean writes accept 0/1 and true/false. GET returns 0/1. |

Read additional values with an explicit GET. The native host test injects these requests into the shared UART transport and checks the resulting cache. These requests leave the firmware's normal polling schedule unchanged. The event tests send a synthetic redraw and a fictional cleaning record to the same parser. They also cover missing and surplus arguments and verify that an event payload stays out of the property cache. All counters are synthetic. The peer does not implement consumable resets, remote steering or updates.

## Shared esp-emu job

Use the simulation Python environment with dependencies from `sim/e2e/emu/requirements.txt`. The shared runtime and its passive BLE controller live in this checkout. Set `ESP_EMU` to the shared job's esp-emu executable and `ESP_EMU_COSIM` to the matching `tools/cosim_tcp` directory.

Use the B9 diagnostic tag for the unified build. Supply the firmware directory from the corresponding robot build job with the two stock 0x160000-byte application slots and these matching artifacts.

```text
bootloader/bootloader.bin
partition_table/partition-table.bin
ota_data_initial.bin
robot_rvc_matter.bin
robot_rvc_matter.elf
```

```sh
python3 -B -m sim.rvc.run --build robot/build --variant B9 --broker
```

The runner assembles a temporary synthetic image with the common `make_flash` helper. Its legacy NVS fixture sets only `nvs.net80211 / opmode = 2` to exercise the previous AP mode at startup. The common runtime uses loopback for local process communication, restricted virtual networking, no port forwarding and a passive BLE responder. The runner prints the application hash, synthetic state transitions, selected numeric diagnostics and test results. It keeps the raw console in memory.

The 72.2 s scenario covers Idle → Running → Paused → Running → SeekingCharger → Charging → Docked. It expects one boot, a Matter endpoint, both GET batches, the seven reports in order, matching acknowledgements, and no unsolicited SET, ACTION or purifier version request. A typical run yields 20 GET replies, seven reports and 27 acknowledgements. A failed check exits nonzero. This test covers firmware startup and the MCU link. Matter commissioning, physical UART timing and Xiaomi Home association require separate tests.

The unified firmware keeps the B9 diagnostic vocabulary. Use `--broker` for the
standard build. It requires the device storage and endpoint milestones and rejects
J1 setup markers. The emulator model is independent of the Rust MCU workspace.

## B9 virtual J1

```sh
python3 -B -m sim.rvc.run --build robot/build-j1 --variant B9 --j1
```

This reuses the same Amicro scenario on UART1. Once the guest prints `RVC-B9 uart_ready`, esp-emu injects one frame into UART0 RX. Its payload describes only the emulator's own virtual AP. Two fixed public strings make the length bytes and little-endian CRC32 printable, so esp-emu 1.5.0 accepts the whole frame through `--inject` without escaping or an extra port. The strings are visible in the simulated process arguments. Keep them synthetic. No network configuration is read from the host.

The test checks UART acceptance, station association, at least one address and the firmware's open DNS-SD window marker. Association and IP events may arrive in either order. The test expects no fabric commit, saved station or completed commissioning. It does not check network discovery from a controller. The temporary flash is discarded on exit.

## Numeric UART statistics over miIO LAN

Build [the diagnostic profile](../../robot/docs/BENCH_DIAGNOSTICS.md) and run

```sh
python3 -B -m sim.rvc.uart_stats --build robot/build-diag
```

The simulator uses a single UDP port forwarded on loopback, a synthetic LAN
enrollment and an Amicro peer. The reader samples the guest using the same
field selection and interval as the bench tool. The guest clock supplies
the elapsed time for the test client. No Matter controller runs during
this scenario. It does not measure concurrent controller traffic.

## FULL startup with BLE and Xiaomi Home SoftAP

The [MJSTG1 workflow](../../.github/workflows/rvc-emu.yml) builds the signed
product with the built-in owner provider, AP and DHCP. It uses a disposable
signing key in a temporary staging tree. The FULL build has neither a J1 setup
channel nor an in-memory Amicro or test provisioning provider. Its standard
UART connects to the external Python peer in the separate MIoT test.

FULL reads both version values from the same [CMakeLists.txt](../../CMakeLists.txt)
as the purifier. Include that file, `tools/release-version.py` and
`tools/release_policy.py` in the staging tree. Run `python3 -B tools/release-version.py --defaults`
at the repository root to see the current pair. Start with a fresh build directory
when moving from a build that cached a bench version.

The [OTA A/B fixtures](../../robot/docs/RVC_OTA.md) use the explicit version
pairs `0.1.0 / 1000` and `0.1.1 / 1001`. SESSION uses `0.1.9 / 1009`.
These labels identify the synthetic test builds. FULL uses the release pair.

To reproduce the FULL build in a fresh staging tree prepared as in the
workflow, use the exported SDK environment and the same temporary test key.
Run the simulator from the repository root with the simulation Python environment.

```sh
(cd "$stage/robot" && idf.py -B build-full \
  -DRVC_XIAOMI_CLOUD=ON -DRVC_MIOT_CONTROL=ON -DRVC_SOFTAP_OWNER=ON \
  -DRVC_UART_DIAGNOSTICS=ON -DSDKCONFIG="$PWD/sdkconfig.full" \
  '-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.cloud;sdkconfig.ota;sdkconfig.softap-owner' build)
python3 -B robot/tests/check_release_version.py "$stage/robot/build-full"
python3 -B -m sim.rvc.owner_boot --build "$stage/robot/build-full"
```

The startup test has no UART peer or port forwarding. It uses two disposable
synthetic flash images without an account or Matter fabric.

* With no saved station or LAN token, a virtual client joins the open AP. The
  firmware reports UDP readiness after DHCP and binding the socket to the AP.
  The client sends no provisioning request. At each successful advertising
  start the virtual HCI controller checks the Matter service data (UUID
  `0xFFF6`) and the Complete Local Name (`0x09`) in the separate 31-byte scan
  response. The expected name is `Mi Robot Vacuum-Mop Essential`.
* With a saved virtual station the firmware must get an IPv4 address and keep
  SoftAP closed.

The controller records only pass/fail flags. This exercise cannot predict
how Apple Home labels the device or confirm Xiaomi account binding.

## SoftAP radio lab in esp-emu

This separate emulator image owns an open test AP named `MJSTG1-esp-emu` and
the AP DHCP server. **Keep the lab build in the emulator.** The same broker
and ESP-IDF event handlers run in the guest. The fixture supplies the public
virtual station profile once the emulator associates with that AP. It takes
no data from a phone and has no enrollment listener. The broker stages the
fixture account, region and time offset with the network. The Cloud transport
is disabled in this lab. It cannot establish Xiaomi Home compatibility.

Build with a separate generated sdkconfig so the two lab settings do not
carry over into a normal firmware build. From the repository root, run

```sh
(cd robot && idf.py -B build-ap -DRVC_SOFTAP_LAB=ON -DSDKCONFIG="$PWD/sdkconfig.lab" \
  '-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.softap-lab' build)
python3 -B -m sim.rvc.softap_lab --build robot/build-ap
```

The runner uses four fresh virtual devices. The first must start its AP,
observe a client, select the fixture station, receive an address and reconnect
after reset without reopening the AP. The second has no matching external AP.
The broker must return to the empty profile and reopen its AP. The third resets
before association and must reopen the AP without a committed owner. The
fourth already has a station and must skip AP mode. The test only prints known event names.

### SESSION with a synthetic UDP client

`--session` selects a separate build with a test-only provider. Keep this
image in esp-emu. [The test provider](session_provider.cpp) runs the client inside the
guest and generates a fresh setup key in RAM. Both sockets bind to the SoftAP
interface and its own address. The client sends one synthetic
`miIO.config_router` request through the firmware's miIO codec and checks the
decrypted reply. The broker decides whether the configuration becomes permanent.
The existing `RVC_SOFTAP_LAB` test remains the default.

Run from the repository root with `stage` set to the absolute path of the
temporary firmware tree prepared for the [FULL build](../../.github/workflows/rvc-emu.yml).
Use the same disposable signing key as that build. Include
`sim/rvc/session_provider.cpp` in the staged tree alongside the Amicro fixture.

```sh
(cd "$stage/robot" && idf.py -B build-session \
  -DPROJECT_VER=0.1.9 -DPROJECT_VER_NUMBER=1009 \
  -DRVC_SOFTAP_UDP_PROVIDER:FILEPATH="$stage/sim/rvc/session_provider.cpp" \
  -DRVC_SOFTAP_LAB=OFF -DRVC_BENCH_J1=OFF -DRVC_BENCH_AMICRO=OFF \
  -DRVC_XIAOMI_CLOUD=ON -DRVC_MIOT_CONTROL=ON -DRVC_UART_DIAGNOSTICS=ON \
  -DSDKCONFIG="$PWD/sdkconfig.session" \
  '-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.cloud;sdkconfig.ota;sdkconfig.softap-lab' build)
python3 -B -m sim.rvc.softap_lab --session --build "$stage/robot/build-session"
```

Use `--case handoff`, `--case configured`, `--case interrupted` or `--case rollback`
to select a single scenario. The runner reports known event names and minimum
free stack and heap bytes. In `handoff`, the guest must commit the candidate
and regain an IPv4 address after restart without a new offer. In `rollback`
the client can receive a valid acknowledgment before the station fails to
connect. The original AP must then reopen. The interrupted case resets after
the AP closes and checks that the AP reopens before a new offer. A device
with a saved station skips the test AP entirely.

All cases use fresh synthetic flash and restricted virtual networking without
port forwarding. The `ready` marker comes from the firmware after the DHCP
assignment event and successful UDP bind. The datagrams travel locally in
lwIP. A physical phone, radio delivery of the datagrams, setup-key negotiation,
Xiaomi Home account binding and MCU behavior are outside this test.

## MIoT reads, optional control and signed profiles

The UART statistics run includes a batch of 21 properties and fills the 24-entry
cache on a virtual device. Exercise the RPC dispatcher with an initially absent
MCU or the signed build with simulated controls using these commands.

```sh
python3 -B -m sim.rvc.miot_rpc --build robot/build-diag --stats --late-mcu
python3 -B -m sim.rvc.miot_rpc --build robot/build-full --control --stats --ota
```

The latter checks idle update state. For local download, confirmation and
rollback tests see [the ESP32 update guide](../../robot/docs/RVC_OTA.md).
The [CI workflow](../../.github/workflows/rvc-emu.yml) builds with a disposable
signing key and a guest without a Xiaomi account.

## Onboard peer for an isolated ESP32

The [onboard fixture](../../robot/docs/BENCH_DIAGNOSTICS.md#onboard-amicro)
uses an in-memory C peer. Its offline smoke test also checks that the emulated
ESP32 transmits zero bytes on UART1. Keep this build isolated from any robot.

For external peers, the Python simulator gives an outstanding poll, result or
report its MIoT transaction budget before polling again. A delayed ACK can span
a normal 500 ms polling interval. The test for this behavior is
`SimTests.test_delayed_uart_does_not_interleave_poll_and_result`.

## Optional serial adapter

`python3 -B -m sim.rvc --port "$MCU_UART" --idle --events` selects an explicit local pySerial adapter for the MCU side of an isolated ESP board at 115200 8N1 with RTS and DTR deasserted. Use the T4/T5 MCU link. J1 is the console. The peer sends synthetic frames and replaces the MCU for this test. Only this mode imports pySerial. Automated tests use an in-memory adapter.

`--events` shows state changes, SET and ACTION. `--trace` includes the MIIO commands and scalar values. Use `--reject-mode` to simulate a refused mode change, `--mop` for the attached mop and `--battery 100` for a full battery.
