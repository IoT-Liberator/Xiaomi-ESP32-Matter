#!/usr/bin/env bash
# The release's historical MCU pin is independent of this protocol fixture.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
revision=$(cat "$here/mcu-revision.txt")
out="$root/build/cooperative/$revision"
source_dir="$out/source"
mkdir -p "$source_dir"
git -C "${MCU_ROOT:?Set MCU_ROOT to a checkout containing $revision}" archive "$revision" |
    tar -xf - -C "$source_dir"
cmp "$root/tests/EXTERNAL_AIR_V1.tsv" "$source_dir/docs/EXTERNAL_AIR_V1.tsv"

# The extracted sources have no .git. Do not stamp a parent ESP32 revision
# into the MCU binary. The firmware and simulator use their own locked crates.
export GIT_CEILING_DIRECTORIES="$out" XTASK_LOCKED=1
cd "$source_dir/mcu"
for board in mb3 vb4 mb5 meb1 za1; do
    cargo xtask sim --suite particles --board "$board" cooperative_auto -- --nocapture
done

# Reuse the pinned MCU's harness and host dependencies only in the build tree.
cp "$here/controller.rs" "$source_dir/sim/cortexsim/examples/companion.rs"
cargo build --manifest-path ../sim/cortexsim/Cargo.toml --release --locked --example companion
cd "$root"
"$here/build-radio.sh" "$out"
AIR_BUILD="$out" python3 -B "$here/scenarios.py" -v "$@"
