# End-to-end simulation on CortexSim

The ESP32's side of a purifier joined over the UART to the controller firmware,
which runs in [CortexSim](https://github.com/IoT-Liberator/CortexSim). The
ESP32's side is a [host process](../e2e/update_host.c) with the firmware's own
update code, or the firmware image in [esp-emu](../e2e/emu/runtime.py). The
scenarios are Python tests. They do not exercise a Matter controller's OTA
Provider or commission a physical device. The design and the limits are in
[END_TO_END_SIMULATION.md](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/END_TO_END_SIMULATION.md).

| File | Purpose |
|---|---|
| [lockstep.py](lockstep.py) | The wire and the clock between a board of `cortexsim-cosim` and the ESP32's side |
| [unit_3h.py](unit_3h.py) | The 3H's flash: stand-in bootloader and stock application, slots, how long a copy takes |
| [host_side.py](host_side.py), [test_update.py](test_update.py) | The ESP32's sender as a host process: seven update scenarios |
| [esp_side.py](esp_side.py), [test_emu.py](test_emu.py) | The ESP32 image in esp-emu, with MIIO LAN: seven scenarios of boot, UART and update |
| [test_paired.py](test_paired.py) | Elite, 4, 4 Pro and Smartmi with their own [controller firmware](../purifiers/README.md) |
| [test_curve.py](test_curve.py) | [AutoCurve](../../docs/AUTO_CURVE.md) between the [image for all five purifiers](../../docs/UNIFIED_IMAGE.md) and each controller, with a restart of the controller |
| [test_filter.py](test_filter.py) | Elite, 4, 4 Pro and Smartmi with a readable filter tag: life, used hours, reset, and the ionizer, plasma and UV outputs |
| [test_restart.py](test_restart.py) | A controller that hangs, on all five: two restarts by its watchdog, then silence until it is unplugged |
| [test_harness.py](test_harness.py) | The harness itself, and that no scenario is missing |

## Pins

[cortexsim-revision.txt](../../cortexsim-revision.txt) holds the full commit of
the simulator, [mcu-revision.txt](../../mcu-revision.txt) the one of the
controller. The launchers refuse another commit of CortexSim or a changed
checkout, build `cortexsim-cosim` into `build/cortexsim/target` and use the
Python client of the same checkout. No package is installed for it.

```sh
git clone https://github.com/IoT-Liberator/CortexSim.git .cortexsim
git -C .cortexsim checkout --detach "$(cat cortexsim-revision.txt)"
```

`CORTEXSIM_ROOT` and `MCU_ROOT` select checkouts elsewhere.

## Run

```sh
python3 -B -m unittest -v sim.cortexsim.test_harness    # no simulator run
sim/cortexsim/run.sh                                    # the host process, seven scenarios
sim/cortexsim/run.sh -k downgrade                       # some of them
```

With the [emulator environment](../e2e/README.md#real-esp32-firmware-with-an-external-mcu)
and the [diagnostic image](#diagnostic-3h-image) (`ESP_EMU`, `ESP_EMU_COSIM`,
`ESP_BUILD`, `E2E_KEYS`):

```sh
sim/cortexsim/run-emu.sh
sim/cortexsim/run-paired.sh meb1 "$PWD/build-matter"
sim/cortexsim/run-curve.sh vb4 "$PWD/build-matter"
SCENARIO=filter sim/cortexsim/run-curve.sh vb4 "$PWD/build-matter"
SCENARIO=particles sim/cortexsim/run-curve.sh vb4 "$PWD/build-matter"
# An older controller replaced by itself. The image needs -DMCU_RELEASE_URL=http://10.0.2.1:18480/stm32
# and the public half of $E2E_KEYS/mcu.pem.
SCENARIO=release sim/cortexsim/run-curve.sh mb3 "$PWD/build-matter"
```

A product whose board the pinned simulator does not have is a failure. Logs go
to `build/cortexsim/`: `results/`, `results-emu/` and `results-paired/`. Each
scenario prints its virtual time and where the host's time went.

The [first workflow](../../.github/workflows/cortexsim-e2e.yml) runs the host
process scenarios on every pull request. The [second](../../.github/workflows/cortexsim-emu.yml)
runs the esp-emu ones by hand or with the `final-validation` label.

## Diagnostic 3H image

Build it with `tools/build-firmware.sh` and
`SDKCONFIG_EXTRA=$PWD/tools/e2e-test-image.kconfig`. Use the same test key
pair for the build's `MCU_SIGNING_PUBKEY` and the launcher's
`E2E_KEYS/mcu.pub.pem` and `E2E_KEYS/mcu.pem`. This image has one large slot
for verbose diagnostics. Keep it out of release artifacts. The
[workflow](../../.github/workflows/cortexsim-emu.yml) records the exact tool
versions and how the temporary keys are made.

The test forwards local miIO traffic and enables HTTP downloads. On macOS the
download path is restricted to loopback. On Linux use an isolated runner or
network namespace. The synthetic flash and eFuse fixtures stay local.

## Time and interrupts

- **Flash takes time.** After a transfer the bootloader erases three sectors
  (3.6 s) and programs the image a byte at a time (16 us each), silent on the
  UART. In `test_update.py` a limit that spans such a copy is longer by exactly
  that: 3.7 s for the stock stand-in, about 6.5 s for this firmware, 3.6 s for the
  moment in the middle of the copy.
- **The copy is stopped by a trap of the simulator** at a chosen address.
- **USART1 of the 3H queues received bytes.** The stand-ins read it once per
  tick and depend on it. The real part has one receive register.
- **Every scenario of `test_emu.py` starts from a fresh copy** of the ESP32's
  flash and eFuse, so their order does not matter.
