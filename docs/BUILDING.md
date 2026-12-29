# Building, commissioning and updating

Build the current ESP32 development source locally with the steps below.
For prebuilt 0.9.2 images, see the [OTA package guide](OTA.md#092-downloads).
Match the [Xiaomi model and application name](PRODUCTS.md) before choosing a file.
The development purifier image can [replace the controller firmware](MCU_UPDATE.md#by-itself)
without a backup. Preserve the original MCU application separately before installation.

| Appliance | Build | Output directory |
| --- | --- | --- |
| 3H, Elite, 4, 4 Pro and Smartmi purifiers | [One image](#the-image-and-its-mcu-key) | `build-matter/` |
| Mi Robot Vacuum-Mop Essential | [MJSTG1 FULL](#mjstg1-full) | `build-rvc-release/` |

Elite, 4 and Smartmi have [simulator coverage](../sim/purifiers/README.md) only.
Their physical compatibility is unverified. See [validation](VALIDATION.md)
for the scope of each test.

## Building the ESP32 firmware

Run the examples from the repository root in Bash. Use Python 3.11 or
later, Git, rsync, OpenSSL and the ESP-IDF build dependencies. The
[Ubuntu workflow](../.github/workflows/build.yml) lists its packages and
uses Python 3.11.15. Host tests also need Clang, LLVM, pkg-config, OpenSSL
and cJSON development files. See [developer checks](DEVELOPER_GUIDE.md).

Use a dedicated SDK directory without spaces. Setup downloads the
[pinned SDK revisions](SDK_INTEGRATION.md#pinned-sdk-pair) and applies
the project's patches. Run setup once for this SDK pair.

```sh
sdk="$HOME/.espressif/xiaomi-matter-sdk"
bash tools/setup-sdk.sh "$sdk"
```

In each build shell, activate both environments in order. Setup installs
the device toolchain. Install the optional `chip-tool` client separately
if you want to run the controller examples below.

```sh
sdk=$(cd "$HOME/.espressif/xiaomi-matter-sdk" && pwd -P)
export ESP_MATTER_PATH="$sdk/esp-matter"
. "$sdk/esp-idf/export.sh"
. "$ESP_MATTER_PATH/export.sh"
python3 -B tools/check-sdk.py
python3 -B tools/release-version.py --defaults
```

This checkout defaults to `0.9.4 9004`. The [version guide](VALIDATION.md#images-and-versions)
distinguishes the experimental selector layout, Operating Profiles and the separate MCU target.

Use a temporary directory
without spaces for the build stage. The purifier helper mirrors the
sources to `MATTER_BUILD_STAGE`, which defaults to a dedicated directory
under `TMPDIR`. Set a different stage per concurrent build. It synchronizes
and removes files in that directory. Keep source files, keys and output
directories outside it.

### ESP32 signing key

For a new development installation, generate the ESP32 key once in a
private directory outside the checkout. Skip generation when you already
have a signing key.

```sh
umask 077
keys="$HOME/.config/xiaomi-matter"
mkdir -p "$keys"
espsecure.py generate_signing_key --version 1 "$keys/ota-signing-key.pem"
```

In each build shell, select the key file. The examples below use the same
path for signing and verification. Keep the key private and retain it
for later updates. A device running a project release accepts OTA images
signed by that release's trusted key. A locally generated key belongs to
a separate update chain. Pull request artifacts use disposable keys.

```sh
export OTA_SIGNING_KEY="$HOME/.config/xiaomi-matter/ota-signing-key.pem"
```

### The image and its MCU key

The image embeds a public key to verify controller images.
Choose one of these two sources for the controller key.

**Published STM32 0.9.1 image for the 0.9.2 release pair.** Set `STM32_DIR` to the directory containing
the [3H release files](MCU_UPDATE.md#choose-and-verify-the-3h-image), then
select the published verification key. Automatic installation also requires a signed file for the exact [target MCU version](../mcu-release.txt) and model.

```sh
export MCU_SIGNING_PUBKEY="$STM32_DIR/mcu-signing-key.pub.pem"
```

**Local STM32 image.** Generate a separate development key once and
select its public half.

```sh
python3 -B tools/sign-mcu-image.py keygen "$HOME/.config/xiaomi-matter/mcu-bench"
export MCU_SIGNING_PUBKEY="$HOME/.config/xiaomi-matter/mcu-bench/mcu-bench.pub.pem"
```

With both key paths set, build and verify the [image for all five purifiers](UNIFIED_IMAGE.md).

```sh
bash tools/build-firmware.sh
python3 -B tools/verify-firmware.py --build build-matter --key "$OTA_SIGNING_KEY"
```

The helper exports the signed application, Matter OTA package, public MCU
key, bootloader, partition table, effective configuration and [size reports](SIZE_BUDGET.md).
The verifier writes `verification.json` and `airpurifier_matter-xiaomi.bin`, the
package for compatible stock firmware.

#### Signing a local controller build

The [STM32 project](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy)
builds and packs the controller application separately. For a locally
packed 3H slot using the development key above, set `STM32_DIR` to its
output directory and use the version of that controller build.

```sh
python3 -B tools/sign-mcu-image.py sign \
  --key "$HOME/.config/xiaomi-matter/mcu-bench/mcu-bench.pem" --version 0.9.1 \
  "$STM32_DIR/app-3h.slot.bin" "$STM32_DIR/app-3h.signed.slot.bin"
python3 -B tools/sign-mcu-image.py verify \
  --public-key build-matter/mcu-signing-key.pub.pem "$STM32_DIR/app-3h.signed.slot.bin"
```

### MJSTG1 FULL

The [robot helper](../tools/build-rvc-release.sh) builds and verifies the
[physical UART profile](../robot/README.md#product-selection) with Xiaomi Home
setup and signed ESP32 updates. It uses a fresh temporary staging directory.
The version argument checks the source version and creates no Git tag.

```sh
read -r version _ < <(python3 -B tools/release-version.py --defaults)
bash tools/build-rvc-release.sh "v$version"
python3 -B tools/xiaomi_ota.py build-rvc-release/robot_rvc_matter.bin
```

The output includes the signed application, its Matter and Xiaomi packages
and `robot-verification.json`. The Amicro controller remains unchanged.

## Commissioning

**First installation from Xiaomi on 3H.** Keep the original Wi-Fi available.
If the original slot remains bootable and no network was imported, the
[trial boot](XIAOMI_BLE_WIFI_PLAN.md#first-installation-on-a-3h) blocks
both Matter and Xiaomi provisioning and returns to Xiaomi after three
60-second starts. Use the BLE setup steps below after confirmation or
when the trial has no bootable fallback.

1. On first start the ESP32 generates its own [setup record](FACTORY_DATA.md).
   The firmware uses shared test attestation. A controller can warn about
   an uncertified accessory or refuse it.
2. Get the QR payload or 11-digit manual code from the compatible
   [3H panel](MIIO_EXTENSIONS.md) or an authenticated local miIO client
   using `matter.get_onboarding`. The [reference client](../tools/matter-onboarding.py)
   needs the device's existing LAN access. Keep setup codes private.
   Reading a code leaves the commissioning window unchanged.
3. While a commissioning window is open, add the accessory in the Matter
   controller. Use Bluetooth LE to supply Wi-Fi settings on an unconfigured
   unit, or use local discovery on the same network as an enrolled unit.
   To add another controller, open pairing mode from a current administrator.
   The [MJSTG1 hotspot](../robot/docs/SOFTAP.md#xiaomi-home-setup) is for Xiaomi Home.
4. Confirm the model, version and available clusters in the controller.
   The [LAN access command](MIIO_LAN_TOKEN_MATTER.md) needs an existing
   Matter administrator. It cannot provide a first commissioning code.

If `chip-tool` is already a controller on the device's fabric, replace
`0x1234` with the appliance's node ID. The first three reads apply to all six models.

```sh
chip-tool basicinformation read product-name 0x1234 0
chip-tool basicinformation read software-version 0x1234 0
chip-tool descriptor read server-list 0x1234 1
```

For a purifier, these reads check [fan and sensor values](MATTER_FEATURES.md).
See the [robot endpoint table](../robot/docs/RVC_MAPPING.md) for MJSTG1.

```sh
chip-tool fancontrol read speed-current 0x1234 1
chip-tool pm25concentrationmeasurement read measured-value 0x1234 2
chip-tool temperaturemeasurement read measured-value 0x1234 3
chip-tool relativehumiditymeasurement read measured-value 0x1234 4
```

## OTA

For a normal upgrade, give the Matter OTA Provider the model's `-ota.bin`
file. Only a higher software version of the same application is eligible.
Set `PROJECT_VER` and `PROJECT_VER_NUMBER` together in the
[root CMake file](../CMakeLists.txt). The number is
`major × 1,000,000 + minor × 1,000 + patch` with components from 0 to 999.
The `-xiaomi.bin` package is for a compatible Xiaomi updater. A matching
[one-boot XDUMPER session](OTA.md#one-boot-matter-backup) uses the separate
maintenance operation.

Matter OTA works without synchronized time. A trial boot checks the
application, MCU communication and applicable network reachability
before confirming the slot. See [boot health](BOOT_HEALTH.md) and
[robot OTA](../robot/docs/RVC_OTA.md). The normal OTA path preserves the
original bootloader, partition table and eFuses. The build commands above
do not contact an appliance.
