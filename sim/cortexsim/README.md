# End-to-end simulation on CortexSim

The same scenarios as the [3H suites](../e2e/README.md) and the [purifier
pairs](../purifiers/README.md), with the controller in
[CortexSim](https://github.com/IoT-Liberator/CortexSim) instead of Renode and
plain Python instead of Robot Framework. Both run side by side until their
results agree. The ESP32's side is unchanged: the [host process](../e2e/update_host.c)
or the firmware image in [esp-emu](../e2e/emu/runtime.py).

| File | Purpose |
|---|---|
| [lockstep.py](lockstep.py) | The wire and the clock between a board of `cortexsim-cosim` and the ESP32's side |
| [unit_3h.py](unit_3h.py) | The 3H's flash: stand-in bootloader and stock application, slots, how long a copy takes |
| [host_side.py](host_side.py), [test_update.py](test_update.py) | The ESP32's sender as a host process: the seven scenarios of `e2e_update.robot` |
| [esp_side.py](esp_side.py), [test_emu.py](test_emu.py) | The ESP32 image in esp-emu, with MIIO LAN: the seven scenarios of [e2e_emu.robot](../e2e/e2e_emu.robot) |
| [test_paired.py](test_paired.py) | Elite, 4, 4 Pro and Smartmi with their own controller firmware: the test of [paired.robot](../purifiers/paired.robot) |
| [test_harness.py](test_harness.py) | The harness itself, and that no scenario of the Robot suites is missing |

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

With the emulator environment and the diagnostic image of the [3H
suite](../e2e/README.md#3h-with-both-processors) (`ESP_EMU`, `ESP_EMU_COSIM`,
`ESP_BUILD`, `E2E_KEYS`):

```sh
sim/cortexsim/run-emu.sh
sim/cortexsim/run-paired.sh meb1 "$PWD/build-meb1"
```

A product whose board the pinned simulator does not have is a failure. Logs go
to `build/cortexsim/`: `results/`, `results-emu/` and `results-paired/`. Each
scenario prints its virtual time and where the host's time went.

The [first workflow](../../.github/workflows/cortexsim-e2e.yml) runs the host
process scenarios on every pull request. The [second](../../.github/workflows/cortexsim-emu.yml)
runs the esp-emu ones by hand or with the `final-validation` label.

## Differences from Renode

- **Flash takes time.** After a transfer the bootloader erases three sectors
  (3.6 s) and programs the image a byte at a time (16 us each), silent on the
  UART. Renode does both in no time. In `test_update.py` a limit that spans such
  a copy is longer by exactly that: 3.7 s for the stock stand-in, about 6.5 s for this
  firmware, 3.6 s for the moment in the middle of the copy. Every other limit is
  the Robot suite's, and those of `test_emu.py` are all unchanged.
- **The copy is stopped by the simulator's own trap** at the same address as with
  `WriteTrap.cs`.
- **USART1 of the 3H queues received bytes**, as in Renode. The stand-ins read it
  once per tick and depend on it. The real part has one receive register.
- **Every scenario of `test_emu.py` starts from a fresh copy** of the ESP32's
  flash and eFuse, so their order does not matter.
