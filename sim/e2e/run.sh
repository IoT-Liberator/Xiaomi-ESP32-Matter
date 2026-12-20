#!/usr/bin/env bash
# Build the simulated 3H firmware, its slot image, the bootloader and stock application
# stand-ins and the ESP32 host process. Run sim/renode/tests/e2e_update.robot in the
# controller checkout, forwarding extra arguments to renode-test.
# See sim/e2e/README.md for the two checkouts. This script uses the MCU Rust toolchain
# with flip-link, Renode 1.16.1 and its Python dependencies, a C compiler, and the
# OpenSSL development files and command-line tool.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
mcu_root=$(cd "${MCU_ROOT:-$root/../Xiaomi-STM32-Embassy}" && pwd)
cd "$mcu_root/mcu"
elf=$(cargo xtask build --sim --release | head -n 1)
packed="$mcu_root/mcu/target/pack/app-3h-sim.slot.bin"
slot="$mcu_root/mcu/target/pack/app-3h-sim.signed.slot.bin"
cargo xtask pack --elf "$elf" --out "$packed"
# Signed as a release would be (docs/MCU_UPDATE.md, "Who made the image"), with a key drawn for this
# run and deleted with it; the ESP32's side is given its public half.
keys=$(umask 077 && mktemp -d)
trap 'rm -rf "$keys"' EXIT
openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out "$keys/mcu.pem" 2>/dev/null
openssl pkey -in "$keys/mcu.pem" -pubout -out "$keys/mcu.pub.pem"
python3 "$root/tools/sign-mcu-image.py" sign --key "$keys/mcu.pem" --version 0.0.0+1 "$packed" "$slot"
key=$(python3 "$root/tools/sign-mcu-image.py" point "$keys/mcu.pub.pem")
rm -f "$keys/mcu.pem"
(cd "$mcu_root/sim/standin" && cargo build --release --locked)
"$root/sim/e2e/build-host.sh"
results="$root/build/e2e/results"
mkdir -p "$results"
cd "$results"
"${RENODE_TEST:-/opt/renode/renode-test}" "$mcu_root/sim/renode/tests/e2e_update.robot" \
  --variable "STANDIN_DIR:$mcu_root/sim/standin/target/thumbv7em-none-eabihf/release" \
  --variable "APP_SLOT:$slot" --variable "APP_KEY:$key" \
  --variable "HOST:$root/build/e2e/update-host" "$@"
