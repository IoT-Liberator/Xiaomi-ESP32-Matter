#!/usr/bin/env bash
# The 3H's MCU update with the ESP32's sender as a host process and the MCU in CortexSim (sim/cortexsim/README.md).
# Builds the simulator, the simulated 3H firmware and its slot image, the stand-ins and the host process, then runs
# sim/cortexsim/test_update.py. Extra arguments go to unittest, for example -k downgrade.
# Needs the checkouts MCU_ROOT and CORTEXSIM_ROOT, the MCU Rust toolchain with flip-link, Python 3.11 or later,
# a C compiler and OpenSSL (development files and command-line tool).
set -euo pipefail
# shellcheck source=sim/cortexsim/common.sh
source "$(dirname "$0")/common.sh"
build_simulator
# Signed as a release would be (docs/MCU_UPDATE.md, "Who made the image"), with a key drawn for this run and deleted
# with it; the ESP32's side is given its public half.
keys=$(umask 077 && mktemp -d)
trap 'rm -rf "$keys"' EXIT
openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out "$keys/mcu.pem" 2>/dev/null
openssl pkey -in "$keys/mcu.pem" -pubout -out "$keys/mcu.pub.pem"
build_mcu_images "$keys/mcu.pem"
E2E_APP_KEY=$(python3 "$root/tools/sign-mcu-image.py" point "$keys/mcu.pub.pem")
rm -f "$keys/mcu.pem"
"$root/sim/e2e/build-host.sh"
export E2E_APP_KEY E2E_HOST="$root/build/e2e/update-host"
run_scenarios "${E2E_RESULTS:-$root/build/cortexsim/results}/update.log" sim.cortexsim.test_update "$@"
