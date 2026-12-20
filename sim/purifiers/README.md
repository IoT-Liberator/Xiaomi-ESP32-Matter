# Purifier profile simulations

The Elite, 4, 4 Pro and Smartmi profiles each have a simulator build and
an OTA candidate. Both use the same controller map. Each candidate has a
distinct project name that stays stable across firmware versions. The ESP32
update handler compares that name with the running application.

| Selector | Model | Simulator project | Candidate project | Renode UART |
|---|---|---|---|---|
| `meb1` | `zhimi.airp.meb1` | `airpurifier_meb1_sim` | `airpurifier_meb1_matter` | USART1 |
| `mb5` | `zhimi.airp.mb5` | `airpurifier_mb5_sim` | `airpurifier_mb5_matter` | USART1 |
| `vb4` | `zhimi.airp.vb4` | `airpurifier_vb4_sim` | `airpurifier_vb4_matter` | UART4 |
| `za1` | `zhimi.airpurifier.za1` | `airpurifier_za1_sim` | `airpurifier_za1_matter` | USART2 |

The ESP32 0.9.2 tests use the [pinned controller source](../../mcu-revision.txt)
for the [STM32/GD32 0.9.1](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy) simulations.
The firmware exchanges UART frames with a Python peer or a controller in
Renode. Each guest uses a synthetic identity and station settings on a
restricted virtual network. These tests cover boot, discovery, UART and
miIO. They do not invoke the Matter commands in the [product table](../../docs/PRODUCTS.md)
through a commissioned controller. Physical compatibility remains unverified
for all four models. Keep simulator binaries and `*.sim.*` transfers in the
emulator.

## Exercise both OTA packages

Export the project's pinned ESP-IDF and ESP-Matter environments and configure
`OTA_SIGNING_KEY` for the build. Set `OTA_PUBLIC_KEY` to the corresponding
public key file. To prepare the Elite candidate, run

```sh
export CANDIDATE_ROOT="$PWD/build/candidates"
profile=meb1
out="$CANDIDATE_ROOT/$profile"
PURIFIER_PROFILE="$profile" PURIFIER_VARIANT=candidate MATTER_BUILD_OUT="$out" \
  ./tools/build-firmware.sh
python3 tools/verify-purifier-candidate.py --profile "$profile" --build "$out" \
  --key "$OTA_PUBLIC_KEY"
```

With the emulator and controller environments below, run
`sim/purifiers/run-candidates.sh meb1`. Omit the selector to run all four after
building each into its own directory. Set `CANDIDATE_RESULTS` to override the
default `build/purifier-results` output directory.

The verifier checks the ESP32 signature and the Matter OTA header and
writes the Xiaomi package alongside the signed application. The emulator
test extracts the Matter payload, checks the Xiaomi CRC and compares both
payloads byte for byte with that application. It stages the shared bytes as
a new image in `ota_1` and checks that the bootloader selected `0x170000`.
After UART and LAN traffic it reads back the ESP32's boot confirmation via
`miIO.info`. It also checks that `miIO.xdumper` rejects a malformed LAN request
without starting a transfer. Discovery and Renode boot the same application
from `ota_0`.

This simulates the first boot after delivery on the reference 4 MiB layout.
It leaves network delivery, acceptance by an OEM updater and the flash
layout of each physical model untested. The 3H controller updater is excluded
on these four profiles.

The paired test loads the Embassy ELF by default. To test signed simulator
transfers instead, set `MCU_TRANSFER_ROOT` to an absolute directory containing
the controller's `*.sim.bin`, `*.sim.json` and `*.sim.sig` files. Set
`MCU_SIGNING_PUBKEY` to the absolute path of the trusted public key. Use
an MCU checkout with `tools/product_transfer.py` and Python 3.11 or later.
The host verifies the manifest, selector and transfer, then passes the
verified payload to Renode at the board's vector address. This path does
not write controller flash over UART.

## Test coverage in CI

The [ESP32 emulation workflow](../../.github/workflows/e2e-emu.yml) runs
both variants of each profile. The simulator build uses the Python peer and
the controller ELF. The candidate build exercises the two ESP32 OTA packages
and the signed controller transfer for Renode. Both the ESP32 application and
the controller manifest use the same temporary P-256 test key.

The workflow also puts each controller transfer and its signed manifest in
the MCU repository's Renode-specific Matter container. The pinned CHIP tool
extracts the payload. The host checks it against the native files before
Renode runs the verified controller bytes. These containers are for simulator
tests only. The `e2e-emu-results` artifact includes the candidate peer and
pair logs and the Robot Framework XML report for each profile.

## esp-emu with the Python peer

Use the [esp-emu environment](../e2e/README.md#real-esp32-firmware-with-an-external-mcu)
and a build directory from [build-firmware.sh](../../tools/build-firmware.sh).
Set `ESP_EMU` and `ESP_EMU_COSIM` as described there. The build directory must
contain the application BIN and ELF, bootloader, partition table and initial
OTA data. Run from the repository root.

```sh
python3 -B -m unittest discover -s sim/purifiers -v
python3 -B -m sim.purifiers.run --profile meb1 --build build-meb1
```

[peer.py](peer.py) is an independent subset of the
[Embassy protocol](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/MIIO_PARITY.md).
It exchanges ASCII UART frames including model-specific startup, polling,
change reports, getters, setters and power toggling on profiles that support
it. The test checks the ESP32's service 91 probe, typed readbacks, Favorite
limits, unavailable filter readings and the absence of the 3H controller
update RPC. The Smartmi test also checks that Manual and toggle are refused.
Measurements and switch states in this peer are synthetic. It has no motor,
sensor, EEPROM, timing model for physical controls or update engine.

A second boot of the same application uses a passive BLE observer and a
loopback DNS-SD query. It checks the complete local name, Matter service data,
commissioning discriminator and device type. The two boots keep the miIO and
DNS-SD forwards separate. `--profile mb3 --build build-matter` runs the 3H
regression using the same two probes.

## esp-emu with the Embassy ELF in Renode

Use the [two-repository setup](../../docs/PRODUCTS.md#local-setup), the
[MCU revision](../../mcu-revision.txt), and the Renode test environment from
the [3H workflow](../../.github/workflows/e2e-emu.yml). Set `MCU_ROOT` to
the absolute path of the STM32 checkout. `RENODE_TEST` selects the runner
when it is outside `/opt/renode`. Run each simulation from its own output
directory to keep Robot Framework logs separate.

```sh
root="$PWD"
profile=meb1
(cd "$MCU_ROOT/mcu" && cargo xtask build --release --board "$profile")
mkdir -p "build/pair-$profile"
cd "build/pair-$profile"
"$root/sim/purifiers/run-paired.sh" "$profile" "$root/build-$profile"
```

[PurifierPair.py](PurifierPair.py) loads the selected ELF at the controller's
vector address using its Renode platform, initializes a simulated EEPROM and
connects the board UART to ESP32 UART1. After an initial five virtual seconds
for ESP32 startup, the two processors advance together. The test checks the
startup sequence, service 91, model identity, and a LAN write and readback
through both processors. It also injects the STM32 suite's particle sample on
the sensor UART, reads PM2.5 through the ESP32 and checks the coarse index
and band on Elite and 4 Pro. On Elite, 4 and 4 Pro, a LAN action advances
Favorite to Auto. Only the two firmware images exchange MIIO frames.
`MCU_ELF` can select an existing ELF from a separate build directory.
For 3H with Renode, use [the existing suite](../e2e/README.md).

These tests leave real sensor calibration, electrical behavior, pairing with
a phone, Cloud operation, and installation on physical hardware unverified.
