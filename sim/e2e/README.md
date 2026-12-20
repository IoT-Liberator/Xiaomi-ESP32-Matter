# End-to-end update simulation

The 3H integration uses the [external MCU checkout](../../docs/PRODUCTS.md#external-controller).
Paths below starting with `mcu/`, `sim/renode/`, `sim/standin/` and
`sim/stock-bootloader/` are relative to that checkout.

This suite exercises the **3H controller update** over UART. On the host
the ESP32 sender runs as a native process. The [paired emulator](#3h-with-both-processors)
boots the ESP32 application alongside a controller in Renode. For other
models see the [four purifier profiles](../purifiers/README.md) and
[MJSTG1](../rvc/README.md). These suites do not exercise a Matter controller's
OTA Provider or commission a physical device.

The design, the scenario list and the limits are in
[docs/END_TO_END_SIMULATION.md](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/END_TO_END_SIMULATION.md).

| File | Purpose |
|---|---|
| `update_host.c` | The ESP32's side as a host process: the firmware's own image store, MIIO engine with service 91, and sender, stepped with the simulation's time. Its header lists what is the firmware's code and what stands in for code that is not built for the host |
| `build-host.sh` | Builds it into `build/e2e/update-host` (C compiler, OpenSSL) |
| `run.sh` | Builds the simulation firmware and its slot image, the stand-in images (`sim/standin`) and the host process, then runs `sim/renode/tests/e2e_update.robot` |

The controller runs on `sim/renode/platforms/ac-m6-b01-e2e.repl` in Renode.
`sim/renode/tests/E2eUpdate.py` is the wire and the clock between the two.

```sh
sim/e2e/run.sh                              # everything
sim/e2e/run.sh --fixture 'Downgrade*'       # one test
```

Reports are written to `build/e2e/results/`.

The host process exchanges one line per step on standard input and output.

```
step <ms> <hex bytes from the MCU, or ->     ->  <hex bytes for the MCU, or -> ext=… gen=… caps=… phase=… sender=… error=… started=… percent=… image=<len>,<crc> version=… boot=…
install app|stock <ms>                       ->  ok | refused
restart <ms>                                 ->  ok        (the ESP32 restarts; its image store is kept)
```

`ext` is the probe of service 91 (`miot_ext_state_t`: 0 unknown, 1 probing, 2 armed, 3 absent),
`gen` its generation, `caps` 91:2, `image` 91:4 (`-` before it is read), `version` 91:5, `boot`
the verdict of `stm32_update_link_observe()` (`stm32_update_boot_t`: 3 observed, 4 confirmed,
5 mismatch). The 3H controller and the stock stand-in receive the update over
[the 3H UART transport](../../docs/MIIO_EXTENSIONS.md).

## Real ESP32 firmware with an external MCU

Use the Python interface from the repository root. The MCU can be a Python model or a second
emulator. The common launcher needs Python 3.11, the passive BLE controller dependencies in
`emu/requirements.txt`, the esp-emu 1.5.0 executable (`ESP_EMU`) and its matching
`tools/cosim_tcp` directory (`ESP_EMU_COSIM`, source commit
`6279ab4acf75f5c0d7d557f7c2d88b40c4a9b283`). The simulator and the ESP-IDF build are separate inputs.

```sh
python3 -m pip install --require-hashes --no-deps -r sim/e2e/emu/requirements.txt
python3 -m unittest discover -s sim/e2e/emu
export ESP_BUILD=/path/to/build
export ESP_EMU=/path/to/esp-emu
export ESP_EMU_COSIM=/path/to/esp-emulator/tools/cosim_tcp
```

This example boots the 3H image and sends one MCU poll over UART1. It uses no Renode,
STM32 image, signing key or MIIO LAN service.

```python
import os
from pathlib import Path
from tempfile import TemporaryDirectory
from sim.e2e.emu.runtime import EspEmu
from sim.e2e.emu.unit import make_flash

build = Path(os.environ["ESP_BUILD"])
name, model = "airpurifier_3h_matter", "zhimi.airpurifier.mb3"
with TemporaryDirectory() as work:
    flash, efuse = Path(work) / "flash.bin", Path(work) / "unit.efuse"
    make_flash(bootloader=build / "bootloader/bootloader.bin",
               partitions=build / "partition_table/partition-table.bin",
               otadata=build / "ota_data_initial.bin", app=build / f"{name}.bin",
               flash=flash, efuse=efuse, model=model)
    with EspEmu(os.environ["ESP_EMU"], flash, efuse, build / f"{name}.elf",
                log=Path(work) / "esp.log") as esp:
        esp.advance(5000)
        esp.send(b"get_down\r")
        esp.advance(100)
        print(esp.now_ns, esp.recv())
```

For the [MJSTG1 adapter](../rvc/README.md), supply its own build and set `name, model` to
`"robot_rvc_matter", "mijia.vacuum.v2"`. The model string sets the synthetic stock record.
The selected application determines firmware behavior. Supply `efuse_bytes=` or `minvs_bytes=`
to use another synthetic fixture. The two Xiaomi layouts share the same offsets. The stock
table leaves the second 0x160000-byte application slot erased. The 3H diagnostics table
has a single 0x2c0000-byte slot. Use a fresh flash and eFuse pair for each independent run.

`advance(ms)` grants relative time. `now_ns` reports the emulator clock at the last stop,
which can start above zero and can jump back on reset. A zero-duration step is a no-op. `recv()` returns available bytes, including incomplete frames,
or `b""` when none are ready. Accumulate until CR in a text protocol and keep any following
bytes for the next frame. The adapter owns the cadence and the dialogue. For instance, answer
a pending `down get_properties` before sending another poll. `reset()` preserves the flash.
`console` contains the emulator's combined output and `log=` selects an optional file.
Leaving the context stops both processes and closes their sockets.

The default user network sets `restrict=yes,dns=127.0.0.1` with no port forwarding.
The passive BLE controller only responds to the firmware. These checks cover boot and UART
traffic. Matter commissioning, discovery, CASE, attribute reports and physical behavior
need separate tests.

The default Bumble process is passive. A test can pass a separate controller
command as `ble_controller=[...]` to observe the HCI configuration of a
particular product. The observer listens on loopback and writes its port on
the first line of stdout. Other instances keep the default controller.

## Commissionable device names

Use the emulator environment above and the normal, two-slot builds. Each
directory must contain the ELF, application binary, bootloader, partition
table and initial OTA data for its product. Run from the repository root.

```sh
python3 -B -m sim.e2e.emu.discovery --build "$ESP_BUILD" --units 3
python3 -B -m sim.e2e.emu.discovery --build "$RVC_BUILD" --robot
```

The [probe](emu/discovery.py) boots each synthetic device with a configured
Wi-Fi station and no Matter fabric. It reads the Matter service data and
the Complete Local Name in the scan response at advertising enable. It
also requests the commissionable DNS-SD record through a loopback UDP
forward to the guest. The TXT record must be active and include the same
discriminator, the [expected name and device type](../../docs/PRODUCTS.md#release-version-and-device-names).
The output reports the number of distinct names across the run. A collision
between two 12-bit discriminators is possible.

This test uses virtual radios. The iPhone pairing screens and the accessory
list in Settings require separate observations.

## 3H with both processors

The [3H launcher](run-emu.sh) runs the ESP32 binary with the Rust application
or a stock stand-in in Renode. The [Robot suite](e2e_emu.robot) and
[ESP adapter](E2eEmu.py) live here. The board and bootloader fixtures and
`E2eUpdate.py` come from the [pinned MCU tree](../../docs/PRODUCTS.md#external-controller).

Use Python 3.11 for the simulation. Install the two MCU requirements files
alongside the emulator requirements above in that environment. Keep the ESP-IDF
and Pigweed environments scoped to the build. The
[workflow](../../.github/workflows/e2e-emu.yml) records the exact tool versions
and the procedure for generating temporary test signing keys.

```sh
MCU_ROOT="$(cd "${MCU_ROOT:-../Xiaomi-STM32-Embassy}" && pwd)"
export MCU_ROOT
python3 -m pip install --require-hashes --no-deps \
  -r "$MCU_ROOT/sim/renode/requirements.txt" \
  -r "$MCU_ROOT/sim/stock-bootloader/requirements.txt" \
  -r sim/e2e/emu/requirements.txt
export RENODE_TEST=/path/to/renode-test
export E2E_KEYS=/path/to/temporary-test-keys
export ESP_BUILD=/path/to/diagnostic-output
./sim/e2e/run-emu.sh -f 'The Image Boots And Both Processors Talk Over The UART'
./sim/e2e/run-emu.sh
```

Build the diagnostic image with `tools/build-firmware.sh` and
`SDKCONFIG_EXTRA=$PWD/tools/e2e-test-image.kconfig`. Use the same test key
pair for the build's `MCU_SIGNING_PUBKEY` and the launcher's
`E2E_KEYS/mcu.pub.pem` and `E2E_KEYS/mcu.pem`. This image has one large slot
for verbose diagnostics. Keep it out of release artifacts.

The seven scenarios cover boot and UART, upgrade, downgrade, a round trip,
a refused signature and loss of power on either side of the transfer.
The 3H update adapter forwards local miIO traffic and enables HTTP downloads.
On macOS the download path is restricted to loopback. On Linux use an
isolated runner or network namespace. The job publishes only reports from
`build/e2e-emu/results/`. The synthetic flash and eFuse fixtures stay local.
