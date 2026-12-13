#!/usr/bin/env bash
# 3H end-to-end simulation with the real ESP32 image (sim/e2e/README.md):
# esp-emu runs the firmware image, Renode runs the MCU firmware and the stand-in bootloader, and
# sim/e2e/E2eEmu.py connects Renode to sim/e2e/emu/runtime.py. Other MCU models
# can use make_flash and EspEmu directly, without this 3H setup (see sim/e2e/README.md).
#
# Needs, besides what sim/e2e/run.sh needs (Rust toolchain of mcu/, Renode 1.16.1 as RENODE_TEST, OpenSSL):
#   MCU_ROOT       the separate MCU checkout, defaulting to the Xiaomi-STM32-Embassy sibling
#   ESP_EMU        the esp-emu 1.5.0 executable (a pinned, checked download; never `esp-emu update`)
#   ESP_EMU_COSIM  the directory of esp-emu's tools/cosim_tcp (wire.py) from the same release
#   ESP_BUILD      an ESP-IDF build directory of this repository (tools/build-firmware.sh output): the image to run
#   E2E_KEYS       a directory with mcu.pem and mcu.pub.pem: the MCU signing key pair whose public half ESP_BUILD
#                  was built with (MCU_SIGNING_PUBKEY). Test keys only, made for this purpose, never a release key.
# and Python with `bumble` (sim/e2e/emu/requirements.txt). Extra arguments go to renode-test.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
: "${ESP_EMU:?}" "${ESP_EMU_COSIM:?}" "${ESP_BUILD:?}" "${E2E_KEYS:?}"
MCU_ROOT=$(cd "${MCU_ROOT:-$root/../Xiaomi-STM32-Embassy}" && pwd)
export MCU_ROOT
cd "$MCU_ROOT/mcu"
elf=$(cargo xtask build --sim --release | head -n 1)
packed="$MCU_ROOT/mcu/target/pack/app-3h-sim.slot.bin"
slot="$MCU_ROOT/mcu/target/pack/app-3h-sim.signed.slot.bin"
cargo xtask pack --elf "$elf" --out "$packed"
python3 "$root/tools/sign-mcu-image.py" sign --key "$E2E_KEYS/mcu.pem" --version 0.0.0+1 "$packed" "$slot"
# The image the ESP32 runs must trust the key the MCU image is signed with.
[[ "$(python3 "$root/tools/sign-mcu-image.py" point "$E2E_KEYS/mcu.pub.pem")" == "$(python3 "$root/tools/sign-mcu-image.py" point "$ESP_BUILD/mcu-signing-key.pub.pem")" ]] \
  || { echo "ESP_BUILD was built with another MCU signing key than E2E_KEYS" >&2; exit 1; }
(cd "$MCU_ROOT/sim/standin" && cargo build --release --locked)
results="${E2E_RESULTS:-$root/build/e2e-emu/results}"
mkdir -p "$results"
cd "$results"
python3 "$root/sim/e2e/emu/unit.py" make-flash --build "$ESP_BUILD" --out unit.bin --efuse unit.efuse
"${RENODE_TEST:-/opt/renode/renode-test}" "$root/sim/e2e/e2e_emu.robot" \
  --variable "STANDIN_DIR:$MCU_ROOT/sim/standin/target/thumbv7em-none-eabihf/release" \
  --variable "APP_SLOT:$slot" --variable "APP_UNSIGNED:$packed" --variable "ESP_EMU:$ESP_EMU" --variable "FLASH:$results/unit.bin" \
  --variable "EFUSE:$results/unit.efuse" --variable "ELF:$ESP_BUILD/airpurifier_3h_matter.elf" \
  "$@"
