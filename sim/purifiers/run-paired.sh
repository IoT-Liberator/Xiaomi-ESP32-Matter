#!/usr/bin/env bash
# Both emulators use the supplied build artifacts. Never connect hardware.
set -euo pipefail
root="$(cd "$(dirname "$0")/../.." && pwd)"
export MCU_ROOT="${MCU_ROOT:-$root/../Xiaomi-STM32-Embassy}"
profile="${1:?Pass meb1, mb5, vb4 or za1}"
case "$profile" in
  meb1|mb5|vb4|za1) ;;
  *) echo "Unsupported simulation profile" >&2; exit 2 ;;
esac
build="$(cd "${2:?Pass the ESP build directory}" && pwd)"
elf="${MCU_ELF:-$MCU_ROOT/mcu/target/sim-$profile/thumbv7em-none-eabihf/release/app-purifier}"
if [[ -n ${MCU_TRANSFER_ROOT:-} ]]; then
  : "${MCU_SIGNING_PUBKEY:?Pass the public key for the signed controller transfer}"
else
  test -f "$elf" || { echo "Missing app-purifier ELF for $profile" >&2; exit 1; }
fi
"${RENODE_TEST:-/opt/renode/renode-test}" "$root/sim/purifiers/paired.robot" \
  --variable "PROFILE:$profile" --variable "ESP_BUILD:$build" --variable "MCU_ELF:$elf"
