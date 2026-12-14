# Purifier profile simulations

The Elite, 4, 4 Pro and Smartmi profiles target emulators only. Two tests
exercise an ESP32 firmware image. Each starts with a synthetic identity,
synthetic station settings, a restricted virtual network and a miIO port
forwarded to loopback. Neither test needs an appliance or a Xiaomi account.

| Selector | Model | ESP32 application | Renode UART |
|---|---|---|---|
| `meb1` | `zhimi.airp.meb1` | `airpurifier_meb1_sim` | USART1 |
| `mb5` | `zhimi.airp.mb5` | `airpurifier_mb5_sim` | USART1 |
| `vb4` | `zhimi.airp.vb4` | `airpurifier_vb4_sim` | UART4 |
| `za1` | `zhimi.airpurifier.za1` | `airpurifier_za1_sim` | USART2 |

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
Favorite to Auto. Only the two firmware images exchange MIIO frames. `MCU_ELF` can select an existing ELF from a separate build directory.
For 3H with Renode, use [the existing suite](../e2e/README.md).

These tests leave real sensor calibration, electrical behavior, pairing with
a phone, Cloud operation, and installation on physical hardware unverified.
