# Building, commissioning and updating

For people who build the firmware themselves. Users start at the [README](../README.md).

The steps below build the **Mi Air Purifier 3H**. For the **MJSTG1**,
use the [robot project](../robot/README.md#build-and-tests) with the same SDK pair.

## Building the ESP32 firmware

Install the exact SDK pair into a path without spaces. The build helper mirrors project sources into an owned temporary directory because upstream GN/IDF linker scripts do not reliably handle spaces.

```sh
./tools/setup-sdk.sh "$HOME/.espressif/airpurifier-sdk"
export ESP_MATTER_PATH="$HOME/.espressif/airpurifier-sdk/esp-matter"
. "$HOME/.espressif/airpurifier-sdk/esp-idf/export.sh"
. "$ESP_MATTER_PATH/export.sh"
```

For the first development build, create two independent key pairs outside the checkout.
Keep both private keys for future updates. If you already have keys, skip generation
and set the two paths below to your existing files.

```sh
umask 077
keys="$HOME/.config/airpurifier"
mkdir -p "$keys"
espsecure.py generate_signing_key --version 1 "$keys/ota-signing-key.pem"
python3 tools/sign-mcu-image.py keygen "$keys/mcu-bench"
```

From the repository root, build and verify the 3H application.

```sh
export OTA_SIGNING_KEY="$HOME/.config/airpurifier/ota-signing-key.pem"
export MCU_SIGNING_PUBKEY="$HOME/.config/airpurifier/mcu-bench/mcu-bench.pub.pem"
./tools/build-firmware.sh
python3 tools/verify-firmware.py
```

Public outputs are copied into `build-matter/`: signed application, Matter OTA container, bootloader, partition table and effective configuration. The signing key is not included in public artifacts. SDK commits are enforced by `sdk-versions.json`; managed components are pinned by `dependencies.lock`.

```sh
./tools/lint.sh
CC=clang ./tools/run-host-tests.sh --sanitize --coverage
```

The pull request workflow generates an ephemeral signing key for build checks. Its artifact cannot update a device signed with your retained private key.

### Purifier simulator builds

After setting up the SDK and a temporary OTA key as above, choose one of
`meb1`, `mb5`, `vb4` or `za1` for a simulation. The output directory and
application descriptor identify the selected profile. For example, the
Elite build produces `build-meb1/airpurifier_meb1_sim.bin` and its ELF.

```sh
PURIFIER_PROFILE=meb1 ./tools/build-firmware.sh
```

[Run the simulator tests](../sim/purifiers/README.md) with that directory.
Use these four builds only in esp-emu. Their STM32 counterparts run in Renode.
They omit the 3H MCU updater and do not require its verification key.

### The image and its MCU key

The default build selects `mb3` and produces the Mi Air Purifier 3H image
in `build-matter/`. The 3H speaks MIIO with service 91 extensions, carries
the MCU updater and trusts one public MCU key. The tagged release embeds
the [release key](MCU_UPDATE.md) for the corresponding 3H controller.
The pull request artifact is `development-firmware-ephemeral-signing-key`.
Both keys of the CI
artifact (the ESP32's OTA key and the MCU key) were drawn for the run and deleted, so it can be
flashed by cable to a development board but trusts no MCU image anyone can sign; the artifact
carries the public MCU key it trusts. A bench that installs MCU images builds the image itself,
with a key of its own kept outside the repository:

```sh
umask 077
MATTER_BUILD_OUT="$PWD/build-mb3" \
  MCU_SIGNING_PUBKEY=~/.config/airpurifier/mcu-bench/mcu-bench.pub.pem ./tools/build-firmware.sh
python3 tools/verify-firmware.py --build build-mb3
grep -x 'CONFIG_MCU_MIIO_EXT=y' build-mb3/sdkconfig.validated
# The MCU firmware, packed (mcu/README.md) and signed with the same key:
python3 tools/sign-mcu-image.py sign --key ~/.config/airpurifier/mcu-bench/mcu-bench.pem \
  --version 0.1.0+1 app-3h.slot.bin app-3h.signed.slot.bin
python3 tools/sign-mcu-image.py verify --public-key build-mb3/mcu-signing-key.pub.pem app-3h.signed.slot.bin
```

`keygen` and `sign` refuse a private key inside the working tree; the build reads only the
public half, and `build-mb3/mcu-signing-key.pub.pem` names the key the image trusts. A bench
key is not the release key: an image built with one does not offer MCU images signed with the
other ([MCU_UPDATE.md](MCU_UPDATE.md), "Who made the image").

The image is built for the manufacturer's partition table, which stays on the unit: a purifier takes the application image only, and nothing here writes a bootloader or a partition table to it. [Storage map](STORAGE_MAP.md) has the layout and the one command that flashes a bare ESP32 development board with the same table; [decision journal](DECISIONS.md) says why there is no other layout.

Host-test prerequisites now include OpenSSL and cJSON development libraries (`pkg-config`):
`brew install openssl cjson` on macOS or `libssl-dev libcjson-dev` on Ubuntu.

The MCU firmware builds from `mcu/` with `cargo xtask build`; `cargo xtask sim` runs the Renode
suites. Both commands run in the [STM32 workspace](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/mcu/README.md).

## Commissioning

Nothing is provisioned by cable. At its first start the unit draws its own commissioning record (passcode, discriminator, verifier) and presents a test attestation chain that is part of the image; commissioners warn about an uncertified device. The owner reads the QR code and the manual pairing code from the unit over authenticated MIIO LAN with `tools/matter-onboarding.py`, which needs the unit's Xiaomi LAN identity; nothing writes that identity yet ([factory data](FACTORY_DATA.md)). No public example PIN is ever enabled.

```sh
chip-tool pairing ble-wifi 0x1234 '<ssid>' '<password>' <passcode> <discriminator>
chip-tool onoff on 0x1234 1
chip-tool fancontrol write speed-setting 8 0x1234 1
chip-tool modeselect change-to-mode 0 0x1234 1
chip-tool pm2_5concentrationmeasurement read measured-value 0x1234 2
chip-tool temperaturemeasurement read measured-value 0x1234 3
chip-tool relativehumiditymeasurement read measured-value 0x1234 4
```

Matter speed 0 means Off;1–15 map to favorite levels 0–14. Actual RPM is exposed in vendor cluster`0xFFF20000`, attribute4. SpeedCurrent/PercentCurrent use the provisional linear RPM model; they are unavailable without valid source telemetry. Noise is a relative index, not dB.

## OTA

Update `PROJECT_VER` in the root `CMakeLists.txt` and set `PROJECT_VER_NUMBER` to
`MAJOR * 1000000 + MINOR * 1000 + PATCH`. Each component must be 0..999.
Both [ESP32 products](PRODUCTS.md#release-version-and-device-names) read these
defaults. Print the pair with `python3 tools/release-version.py --defaults`.
Use a fresh build directory for the [robot](../robot/README.md#product-selection)
if an earlier configuration cached a bench version. To build the 3H from
these defaults, use the same retained signing key.

```sh
./tools/build-firmware.sh
python3 tools/verify-firmware.py
```

Supply `build-matter/airpurifier_3h_matter-ota.bin` to a Matter OTA Provider. See [OTA procedure](OTA.md). OTA requires synchronized time. A new image is confirmed only when Matter has started, the MCU answers a full readback and the unit is reachable on its network; otherwise the application returns the unit to the previous slot ([boot health check](BOOT_HEALTH.md)).
