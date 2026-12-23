#!/usr/bin/env bash
# One product's ESP32 image in esp-emu and its controller firmware in CortexSim (sim/cortexsim/README.md).
#   run-paired.sh <meb1|mb5|vb4|za1> <ESP build directory>
# Both emulators use the supplied build artifacts. Never connect hardware. MCU_ELF selects another controller ELF;
# MCU_TRANSFER_ROOT with MCU_SIGNING_PUBKEY selects a signed transfer; PURIFIER_VARIANT=candidate the candidate image.
set -euo pipefail
: "${ESP_EMU:?}" "${ESP_EMU_COSIM:?}"
profile="${1:?Pass meb1, mb5, vb4 or za1}"
case "$profile" in
  meb1|mb5|vb4|za1) ;;
  *) echo "Unsupported simulation profile" >&2; exit 2 ;;
esac
E2E_ESP_BUILD="$(cd "${2:?Pass the ESP build directory}" && pwd)"
# shellcheck source=sim/cortexsim/common.sh
source "$(dirname "$0")/common.sh"
E2E_MCU_ELF="${MCU_ELF:-$MCU_ROOT/mcu/target/sim-$profile/thumbv7em-none-eabihf/release/app-purifier}"
export E2E_ESP_BUILD E2E_MCU_ELF
if [[ -n ${MCU_TRANSFER_ROOT:-} ]]; then
  : "${MCU_SIGNING_PUBKEY:?Pass the public key for the signed controller transfer}"
else
  test -f "$E2E_MCU_ELF" || { echo "Missing app-purifier ELF for $profile" >&2; exit 1; }
fi
build_simulator
require_boards "$profile"
results="${E2E_RESULTS:-$root/build/cortexsim/results-paired}"
run_scenarios "$results/pair-$profile-${PURIFIER_VARIANT:-sim}.log" sim.cortexsim.test_paired -k "test_$profile"
