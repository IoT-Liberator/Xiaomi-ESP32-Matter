#!/usr/bin/env bash
# Host tests of the shared Bluetooth LE advertiser and host (docs/XIAOMI_BLE.md): the arbitration
# rule, the vendor's advertisement, the connection router, the vendor's registration and login,
# its Wi-Fi set-up frames,
# and the coordinator itself against a
# stand-in for NimBLE (tests/support/nimble) with a model of the Matter SDK's BLE manager.
set -euo pipefail
cd "$(dirname "$0")/.."
out=build/host-tests/ble
mkdir -p "$out"
flags=(-DMIOT_HOST_TEST -I. -Imain -std=c11 -Wall -Wextra -Werror -g)
coverage=0
for arg in "$@"; do
  case "$arg" in
    --sanitize) flags+=(-fsanitize=address,undefined -fno-omit-frame-pointer) ;;
    --coverage) flags+=(-fprofile-instr-generate -fcoverage-mapping); coverage=1 ;;
    *) exit 2 ;;
  esac
done
source tools/host-compilers.sh
cc=${CC:-cc}
python3 -m unittest discover -s tests -p "xiaomi_ble_build_test.py"
"$cc" "${flags[@]}" -o "$out/arbiter_test" tests/ble_adv_arbiter_test.c main/ble_adv_arbiter.c
LLVM_PROFILE_FILE="$out/arbiter.profraw" "$out/arbiter_test"
"$cc" "${flags[@]}" -o "$out/beacon_test" tests/xiaomi_beacon_test.c main/xiaomi_beacon.c
LLVM_PROFILE_FILE="$out/beacon.profraw" "$out/beacon_test"
"$cc" "${flags[@]}" -o "$out/router_test" tests/ble_router_test.c main/ble_router.c
LLVM_PROFILE_FILE="$out/router.profraw" "$out/router_test"
"$cc" "${flags[@]}" -o "$out/auth_test" tests/xiaomi_ble_auth_test.c main/xiaomi_ble_auth.c
LLVM_PROFILE_FILE="$out/auth.profraw" "$out/auth_test"
"$cc" "${flags[@]}" -o "$out/net_test" tests/xiaomi_ble_net_test.c main/xiaomi_ble_net.c
LLVM_PROFILE_FILE="$out/net.profraw" "$out/net_test"
"$cc" "${flags[@]}" -o "$out/session_test" tests/xiaomi_ble_session_test.c \
  main/xiaomi_ble_session.c main/xiaomi_ble_auth.c main/xiaomi_ble_net.c main/ble_router.c
LLVM_PROFILE_FILE="$out/session.profraw" "$out/session_test"
# The fixture compiles main/ble_coordinator.c into itself, to start every test from its initial
# state: the coordinator's own coverage is reported for the fixture's source file.
"$cc" "${flags[@]}" -Itests/support/nimble -o "$out/coordinator_test" tests/ble_coordinator_test.c \
  main/ble_adv_arbiter.c main/ble_router.c main/xiaomi_beacon.c main/xiaomi_ble_session.c \
  main/xiaomi_ble_auth.c main/xiaomi_ble_net.c
LLVM_PROFILE_FILE="$out/coordinator.profraw" "$out/coordinator_test"
if (( coverage )); then
  if command -v xcrun >/dev/null; then
    profdata=$(xcrun --find llvm-profdata)
    cov=$(xcrun --find llvm-cov)
  else
    profdata=llvm-profdata
    cov=llvm-cov
  fi
  "$profdata" merge -sparse "$out/arbiter.profraw" "$out/beacon.profraw" "$out/router.profraw" \
    "$out/auth.profraw" "$out/net.profraw" "$out/session.profraw" "$out/coordinator.profraw" -o "$out/ble.profdata"
  sources=("$PWD/main/ble_adv_arbiter.c" "$PWD/main/xiaomi_beacon.c" "$PWD/main/ble_router.c"
           "$PWD/main/xiaomi_ble_auth.c" "$PWD/main/xiaomi_ble_net.c" "$PWD/main/xiaomi_ble_session.c"
           "$PWD/main/ble_coordinator.c")
  objects=("$out/arbiter_test" -object "$out/beacon_test" -object "$out/router_test"
           -object "$out/auth_test" -object "$out/net_test" -object "$out/session_test" -object "$out/coordinator_test")
  "$cov" report "${objects[@]}" -instr-profile="$out/ble.profdata" "${sources[@]}" | tee "$out/coverage.txt"
  "$cov" export "${objects[@]}" -instr-profile="$out/ble.profdata" "${sources[@]}" > "$out/coverage.json"
  python3 - "$out/coverage.json" <<'PY'
import json, sys
files = json.load(open(sys.argv[1]))['data'][0]['files']
assert len(files) == 7, [entry['filename'] for entry in files]
for entry in files:
    assert entry['summary']['lines']['percent'] >= 95, (entry['filename'], entry['summary']['lines'])
PY
fi
