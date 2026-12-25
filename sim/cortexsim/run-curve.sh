#!/usr/bin/env bash
# The ESP32 image for all five purifiers with one controller: AutoCurve (sim/cortexsim/test_curve.py), or with
# SCENARIO=filter the filter tag and the outputs (test_filter.py), with SCENARIO=particles PM1 and PM10
# (test_particles.py), with SCENARIO=restart a controller that hangs
# (test_restart.py).
#   run-curve.sh <mb3|meb1|mb5|vb4|za1> <directory of the PURIFIER_PROFILE=all build>
# Needs what run-emu.sh needs, and the controller of the profile built with `cargo xtask build --board <profile>`.
set -euo pipefail
: "${ESP_EMU:?}" "${ESP_EMU_COSIM:?}"
profile="${1:?Pass mb3, meb1, mb5, vb4 or za1}"
E2E_ESP_BUILD="$(cd "${2:?Pass the ESP build directory}" && pwd)"
export E2E_ESP_BUILD
# shellcheck source=sim/cortexsim/common.sh
source "$(dirname "$0")/common.sh"
build_simulator
if [[ $profile == mb3 ]]; then
  require_boards 3h
  # SCENARIO=release needs the key that the ESP32 image was built with.
  keys=${E2E_KEYS:-}
  if [[ -z $keys ]]; then
    keys=$(umask 077 && mktemp -d)
    trap 'rm -rf "$keys"' EXIT
    openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out "$keys/mcu.pem" 2>/dev/null
  fi
  build_mcu_images "$keys/mcu.pem"
else
  require_boards "$profile"
fi
run_scenarios "${E2E_RESULTS:-$root/build/cortexsim/results-paired}/${SCENARIO:-curve}-$profile.log" "sim.cortexsim.test_${SCENARIO:-curve}" -k "test_$profile"
