#!/usr/bin/env bash
# Run the actual candidate BIN and ELF against both controller peers.
set -euo pipefail
root="$(cd "$(dirname "$0")/../.." && pwd)"
export MCU_ROOT="${MCU_ROOT:-$root/../Xiaomi-STM32-Embassy}"
export PURIFIER_VARIANT=candidate
outputs="${CANDIDATE_ROOT:-$root/build/candidates}"
logs="${CANDIDATE_RESULTS:-$root/build/purifier-results}"
cd "$root"
if [[ $# == 0 ]]; then set -- meb1 mb5 vb4 za1; fi
for profile; do
  case "$profile" in
    meb1|mb5|vb4|za1) ;;
    *) echo "Unsupported candidate profile" >&2; exit 2 ;;
  esac
  build="$(cd "$outputs/$profile" && pwd)"
  mkdir -p "$logs/$profile"
  python3 -B -m sim.purifiers.run --profile "$profile" --build "$build" --packaged \
    | tee "$logs/$profile/peer.log"
  (
    cd "$logs/$profile"
    bash "$root/sim/purifiers/run-paired.sh" "$profile" "$build" | tee pair.log
  )
done
