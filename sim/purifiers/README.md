# Purifier profile simulations

The [one purifier image](../../docs/UNIFIED_IMAGE.md) runs here as each of the five models.
The model comes from the synthetic settings on its flash.

| Selector | Model | Controller UART |
|---|---|---|
| `mb3` | `zhimi.airpurifier.mb3` | USART1 |
| `meb1` | `zhimi.airp.meb1` | USART1 |
| `mb5` | `zhimi.airp.mb5` | USART1 |
| `vb4` | `zhimi.airp.vb4` | UART4 |
| `za1` | `zhimi.airpurifier.za1` | USART2 |

The tests use the [pinned controller source](../../mcu-revision.txt) of the
[STM32/GD32 firmware](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy).
The firmware exchanges UART frames with a Python peer or a controller in
[CortexSim](../cortexsim/README.md). Each guest uses a synthetic identity and station settings on a
restricted virtual network. These tests cover boot, discovery, UART and
miIO. They do not invoke the Matter commands in the [product table](../../docs/PRODUCTS.md)
through a commissioned controller. Keep `*.sim.*` transfers in the emulator.

## Exercise both OTA packages

[Build and verify](../../docs/BUILDING.md) the image. With the emulator environment below, run

```sh
python3 -B -m sim.purifiers.run --profile meb1 --build build-matter --packaged
```

The verifier checks the ESP32 signature and the Matter OTA header and
writes the Xiaomi package alongside the signed application. The emulator
test extracts the Matter payload, checks the Xiaomi CRC and compares both
payloads byte for byte with that application. It stages the shared bytes as
a new image in `ota_1` and checks that the bootloader selected `0x170000`.
After UART and LAN traffic it reads back the ESP32's boot confirmation via
`miIO.info`. It also checks that `miIO.xdumper` rejects a malformed LAN request
without starting a transfer. Discovery and the paired test boot the same application
from `ota_0`.

This simulates the first boot after delivery on the reference 4 MiB layout.
It leaves network delivery, acceptance by an OEM updater and the flash
layout of each physical model untested.

The paired test loads the Embassy ELF by default. To test signed simulator
transfers instead, set `MCU_TRANSFER_ROOT` to an absolute directory containing
the controller's `*.sim.bin`, `*.sim.json` and `*.sim.sig` files. Set
`MCU_SIGNING_PUBKEY` to the absolute path of the trusted public key. Use
an MCU checkout with `tools/product_transfer.py` and Python 3.11 or later.
The host verifies the manifest, selector and transfer, then passes the
verified payload to CortexSim at the board's vector address. This path does
not write controller flash over UART.

## Test coverage in CI

The [ESP32 emulation workflow](../../.github/workflows/cortexsim-emu.yml) runs
the image as each of the five models beside the Python peer, from both OTA packages, and beside
the controller's own firmware. The controller also comes from a signed transfer, whose manifest
uses the same temporary P-256 test key as the application.

The workflow also puts each controller transfer and its signed manifest in
the MCU repository's simulator-only Matter container. The pinned CHIP tool
extracts the payload. The host checks it against the native files before
CortexSim runs the verified controller bytes. These containers are for simulator
tests only. The `cortexsim-emu-results-products` artifact includes the peer and pair logs
of each profile.

## esp-emu with the Python peer

Use the [esp-emu environment](../e2e/README.md#real-esp32-firmware-with-an-external-mcu)
and a build directory from [build-firmware.sh](../../tools/build-firmware.sh).
Set `ESP_EMU` and `ESP_EMU_COSIM` as described there. The build directory must
contain the application BIN and ELF, bootloader, partition table and initial
OTA data. Run from the repository root.

```sh
python3 -B -m unittest discover -s sim/purifiers -v
python3 -B -m sim.purifiers.run --profile meb1 --build build-matter
```

[peer.py](peer.py) is an independent subset of the
[Embassy protocol](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/MIIO_PARITY.md).
It exchanges ASCII UART frames including model-specific startup, polling,
change reports, getters, setters and power toggling on profiles that support
it. The test checks the ESP32's service 91 probe, typed readbacks, Favorite
limits, unavailable filter readings and the MCU update methods. The Smartmi test also checks that Manual and toggle are refused.
Measurements and switch states in this peer are synthetic. It has no motor,
sensor, EEPROM, timing model for physical controls or update engine.

A second boot of the same application uses a passive BLE observer and a
loopback DNS-SD query. It checks the complete local name, Matter service data,
commissioning discriminator and device type. The two boots keep the miIO and
DNS-SD forwards separate.

## esp-emu with the Embassy ELF in CortexSim

Use the [two-repository setup](../../docs/PRODUCTS.md#local-setup) with the
[MCU revision](../../mcu-revision.txt) and the [CortexSim checkout](../cortexsim/README.md#pins).
Set `MCU_ROOT` to the absolute path of the STM32 checkout.

```sh
profile=meb1
(cd "$MCU_ROOT/mcu" && cargo xtask build --board "$profile")
sim/cortexsim/run-paired.sh "$profile" "$PWD/build-matter"
```

[test_paired.py](../cortexsim/test_paired.py) loads the selected ELF at the
controller's vector address on its board, initializes a simulated EEPROM and
connects the board UART to ESP32 UART1. After an initial five virtual seconds
for ESP32 startup, the two processors advance together. The test checks the
startup sequence, service 91, model identity, and a LAN write and readback
through both processors. It also injects the STM32 suite's particle sample on
the sensor UART, reads PM2.5 through the ESP32 and checks the coarse index
and band on Elite and 4 Pro. On Elite, 4 and 4 Pro, a LAN action advances
Favorite to Auto. Only the two firmware images exchange MIIO frames.
`MCU_ELF` can select an existing ELF from a separate build directory.
For the 3H, use [its own scenarios](../cortexsim/README.md).

These tests leave real sensor calibration, electrical behavior, pairing with
a phone, Cloud operation, and installation on physical hardware unverified.
