#!/usr/bin/env bash
# The 3H with the real ESP32 image in esp-emu and the MCU in CortexSim (sim/cortexsim/README.md): builds the MCU's
# side and runs sim/cortexsim/test_emu.py. Extra arguments go to unittest, for example -k boots.
#
# Needs, besides what sim/cortexsim/run.sh needs:
#   ESP_EMU        the esp-emu 1.5.0 executable (a pinned, checked download; never `esp-emu update`)
#   ESP_EMU_COSIM  the directory of esp-emu's tools/cosim_tcp (wire.py) from the same release
#   ESP_BUILD      an ESP-IDF build directory of this repository (tools/build-firmware.sh output): the image to run
#   E2E_KEYS       a directory with mcu.pem and mcu.pub.pem: the MCU signing key pair whose public half ESP_BUILD
#                  was built with (MCU_SIGNING_PUBKEY). Test keys only, made for this purpose, never a release key.
# and Python with `bumble` (sim/e2e/emu/requirements.txt).
set -euo pipefail
: "${ESP_EMU:?}" "${ESP_EMU_COSIM:?}" "${ESP_BUILD:?}" "${E2E_KEYS:?}"
# shellcheck source=sim/cortexsim/common.sh
source "$(dirname "$0")/common.sh"
ESP_BUILD=$(cd "$ESP_BUILD" && pwd)
# The image the ESP32 runs must trust the key the MCU image is signed with.
[[ "$(python3 "$root/tools/sign-mcu-image.py" point "$E2E_KEYS/mcu.pub.pem")" == "$(python3 "$root/tools/sign-mcu-image.py" point "$ESP_BUILD/mcu-signing-key.pub.pem")" ]] \
  || { echo "ESP_BUILD was built with another MCU signing key than E2E_KEYS" >&2; exit 1; }
build_simulator
build_mcu_images "$E2E_KEYS/mcu.pem"
E2E_RESULTS="${E2E_RESULTS:-$root/build/cortexsim/results-emu}"
mkdir -p "$E2E_RESULTS"
E2E_RESULTS=$(cd "$E2E_RESULTS" && pwd)
export E2E_RESULTS E2E_FLASH="$E2E_RESULTS/unit.bin" E2E_EFUSE="$E2E_RESULTS/unit.efuse"
export E2E_ESP_ELF="$ESP_BUILD/airpurifier_3h_matter.elf"
python3 "$root/sim/e2e/emu/unit.py" make-flash --build "$ESP_BUILD" --out "$E2E_FLASH" --efuse "$E2E_EFUSE"
run_scenarios "$E2E_RESULTS/emu.log" sim.cortexsim.test_emu "$@"
