# shellcheck shell=bash
# Sourced by the launchers of this directory. Sets root, MCU_ROOT and CORTEXSIM_ROOT, and defines the shared steps.
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
MCU_ROOT=$(cd "${MCU_ROOT:-$root/../Xiaomi-STM32-Embassy}" && pwd)
export MCU_ROOT

# Checks that CORTEXSIM_ROOT is the pinned commit, unchanged, and builds cortexsim-cosim from it. Its own Python
# client is used from the same checkout. The build goes to build/cortexsim/target, never into the checkout.
build_simulator() {
  local pin head
  pin=$(cat "$root/cortexsim-revision.txt")
  [[ $pin =~ ^[0-9a-f]{40}$ ]] || { echo "cortexsim-revision.txt must hold a full commit" >&2; return 1; }
  CORTEXSIM_ROOT=$(cd "${CORTEXSIM_ROOT:-$root/.cortexsim}" && pwd) || return 1
  [[ $(git -C "$CORTEXSIM_ROOT" rev-parse --show-toplevel) -ef $CORTEXSIM_ROOT ]] \
    || { echo "$CORTEXSIM_ROOT is not a checkout of its own" >&2; return 1; }
  head=$(git -C "$CORTEXSIM_ROOT" rev-parse HEAD)
  [[ $head == "$pin" ]] || { echo "CortexSim is at $head, cortexsim-revision.txt says $pin" >&2; return 1; }
  [[ -z $(git -C "$CORTEXSIM_ROOT" status --porcelain) ]] || { echo "$CORTEXSIM_ROOT has local changes" >&2; return 1; }
  (cd "$CORTEXSIM_ROOT" && CARGO_TARGET_DIR="$root/build/cortexsim/target" \
    cargo ${CORTEXSIM_TOOLCHAIN:++"$CORTEXSIM_TOOLCHAIN"} build --release --locked -p cortexsim-run --bin cortexsim-cosim)
  export CORTEXSIM_ROOT CORTEXSIM_COSIM="$root/build/cortexsim/target/release/cortexsim-cosim"
}

# require_boards <name>...: fails unless the simulator just built has every one of them.
require_boards() {
  (cd "$root" && python3 -B - "$@" <<'PY'
import os
import sys
from sim.cortexsim.lockstep import Cosim

with Cosim(os.environ['CORTEXSIM_COSIM']) as simulator:
    boards = {board['name'] for board in simulator.server['boards']}
missing = [name for name in sys.argv[1:] if name not in boards]
if missing:
    sys.exit('The pinned cortexsim-cosim has no board %s, only %s.' % (', '.join(missing), ', '.join(sorted(boards))))
PY
  )
}

# build_mcu_images <private key>: the 3H simulation firmware as a slot image signed with that key, and the stand-in
# bootloader and stock application.
build_mcu_images() {
  local elf
  elf=$(cd "$MCU_ROOT/mcu" && cargo xtask build --sim --release | head -n 1)
  export E2E_APP_UNSIGNED="$MCU_ROOT/mcu/target/pack/app-3h-sim.slot.bin"
  export E2E_APP_SLOT="$MCU_ROOT/mcu/target/pack/app-3h-sim.signed.slot.bin"
  (cd "$MCU_ROOT/mcu" && cargo xtask pack --elf "$elf" --out "$E2E_APP_UNSIGNED")
  python3 "$root/tools/sign-mcu-image.py" sign --key "$1" --version 0.0.0+1 "$E2E_APP_UNSIGNED" "$E2E_APP_SLOT"
  (cd "$MCU_ROOT/sim/standin" && cargo build --release --locked)
  export E2E_STANDIN_DIR="$MCU_ROOT/sim/standin/target/thumbv7em-none-eabihf/release"
}

# run_scenarios <log> <module> [unittest arguments]: the output is kept in the log too.
run_scenarios() {
  local log=$1 module=$2
  shift 2
  mkdir -p "$(dirname "$log")"
  (cd "$root" && python3 -B -m unittest -v "$module" "$@" 2>&1) | tee "$log"
}
