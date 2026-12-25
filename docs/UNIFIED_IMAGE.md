# One image for five purifiers

`airpurifier_matter` is the one ESP32 image for the 3H, Elite, 4, 4 Pro and Smartmi. It holds the MIIO map,
limits, Matter endpoints and update method of each model and selects one set when it starts. It also
[brings the controller firmware](MCU_UPDATE.md#by-itself) that belongs with it.

## What depends on the model

The model selects only what the hardware and the wire fix: MIIO addresses and ranges, the number of
fan speeds, the preset, fault codes, the speed at 100% and the bootloader. Everything else follows
what the controller publishes, for example the particle sensor, PM1, PM10 and
[AutoCurve](AUTO_CURVE.md).

## How the model is found

1. The model stored by an earlier start, in NVS (`purifier`, `kind`).
2. `ot_config.psm_model` in the settings of the original Xiaomi firmware (`minvs`), which stay on
   the unit. The result is stored.
3. The controller itself. While the model is unknown, the ESP32 sends `down MIIO_model_req` and
   nothing else, and Matter does not start.

A controller that announces another supported model than the one in use is right. The ESP32 stores
that model and restarts once. If it cannot be stored there is no restart.

The original Elite controller firmware does not contain `MIIO_model_req`. It is recognized from the
stored settings, or from the line it sends when it starts.

## Over an image for one model

An installed image for one model accepts updates only under its own name, such as
`airpurifier_vb4_matter`. [rename-image.py](../tools/rename-image.py) gives this image that name and signs it again:

```sh
python3 tools/rename-image.py build-matter/airpurifier_matter-ota.bin airpurifier_vb4_matter \
  "$OTA_SIGNING_KEY" airpurifier_vb4_matter-ota.bin
```

The code inside is the same. Once it runs, it accepts `airpurifier_matter`, and `airpurifier_matter` accepts only
itself. No model's image can take its place again over the network.

## Limits

- The verifier below prints the room left in the 1,441,792-byte slot. Every model's code takes part of
  it on every unit.
- The image is tested in the emulator only.

## Build and test

[BUILDING.md](BUILDING.md) builds and verifies the image. `tools/run-purifier-wire-tests.sh` and
`tools/run-unified-tests.sh` run the controller tests on code that selects the model at the start. The first also
compiles the code with a fixed model, which only these host tests do. With the
[emulator environment](../sim/purifiers/README.md):

```sh
python3 -m sim.purifiers.run --build build-matter --profile vb4
python3 -m sim.purifiers.unknown --build build-matter --settings zhimi.unknown.x1 --profile vb4
```
