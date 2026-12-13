#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
out=build/host-tests/wifi-broker
mkdir -p "$out"
flags=(-Imain -std=c++17 -Wall -Wextra -Werror -g)
coverage=0
for arg in "$@"; do
  case "$arg" in
    --sanitize) flags+=(-fsanitize=address,undefined -fno-omit-frame-pointer) ;;
    --coverage) flags+=(-fprofile-instr-generate -fcoverage-mapping); coverage=1 ;;
    *) echo "Usage: $0 [--coverage] [--sanitize]" >&2; exit 2 ;;
  esac
done
source tools/host-compilers.sh
cxx=${CXX:-c++}
"$cxx" "${flags[@]}" tests/wifi_broker_test.cpp main/wifi_broker.cpp -o "$out/core_test"
LLVM_PROFILE_FILE="$out/core.profraw" "$out/core_test"
# The adapters ask the storage map for their partition, the device record range; the NVS fixture
# asserts it.
cc=${CC:-cc}
map_flags=()
for flag in "${flags[@]}"; do [[ "$flag" == -std=* ]] || map_flags+=("$flag"); done
for source in main/storage_map.c tests/support/storage_map/nvs_flash_stub.c; do
  "$cc" "${map_flags[@]}" -std=c11 -Itests/support/storage_map -c "$source" -o "$out/$(basename "$source" .c).o"
done
"$cxx" "${flags[@]}" -Itests/support/wifi_broker_nvs tests/wifi_broker_nvs_test.cpp \
  main/wifi_broker.cpp main/wifi_broker_nvs.cpp "$out/storage_map.o" "$out/nvs_flash_stub.o" \
  -o "$out/nvs_test"
LLVM_PROFILE_FILE="$out/nvs.profraw" "$out/nvs_test"
# The MIIO wire codec: a request made with the token a factory reset replaced is refused.
"$cc" "${map_flags[@]}" -std=c11 -DMIOT_HOST_TEST $(pkg-config --cflags openssl) -c main/miio_wire.c \
  -o "$out/miio_wire.o"
"$cc" "${map_flags[@]}" -std=c11 -c main/stock_records.c -o "$out/stock_records.o"
"$cxx" "${flags[@]}" -I. -pthread tests/wifi_broker_platform_test.cpp \
  main/wifi_broker.cpp main/xiaomi_enrollment.cpp "$out/storage_map.o" "$out/stock_records.o" "$out/nvs_flash_stub.o" \
  "$out/miio_wire.o" $(pkg-config --libs openssl) -o "$out/platform_test"
LLVM_PROFILE_FILE="$out/platform.profraw" "$out/platform_test"
# Re-run the same synthetic adapters with the robot profile. The wrong model
# case must also reject the 3H, and vice versa.
# Exercise the automatic Xiaomi Home hotspot separately from the synthetic AP provider.
run_robot_profile() {
  local name=$1
  shift
  "$cxx" "${flags[@]}" -DMIOT_PRODUCT_MJSTG1=1 -DRVC_SOFTAP=1 "$@" -Irobot/main -I. -pthread \
    tests/wifi_broker_platform_test.cpp main/wifi_broker.cpp main/xiaomi_enrollment.cpp \
    "$out/storage_map.o" "$out/stock_records.o" "$out/nvs_flash_stub.o" "$out/miio_wire.o" \
    $(pkg-config --libs openssl) -o "$out/${name}_test"
  LLVM_PROFILE_FILE="$out/$name.profraw" "$out/${name}_test"
}
run_robot_profile platform_rvc
run_robot_profile platform_rvc_owner -DRVC_SOFTAP_OWNER=1
"$cxx" "${flags[@]}" -pthread tests/xiaomi_enrollment_test.cpp \
  main/wifi_broker.cpp main/xiaomi_enrollment.cpp -o "$out/enrollment_test"
LLVM_PROFILE_FILE="$out/enrollment.profraw" "$out/enrollment_test"
if (( coverage )); then
  if command -v xcrun >/dev/null; then
    profdata=$(xcrun --find llvm-profdata)
    cov=$(xcrun --find llvm-cov)
  else
    profdata=llvm-profdata
    cov=llvm-cov
  fi
  # Keep profiles separate: distinct fixture mains must not collide in a merged profile.
  for suite in core nvs platform enrollment; do
    source=wifi_broker.cpp
    [[ "$suite" != nvs ]] || source=wifi_broker_nvs.cpp
    [[ "$suite" != platform ]] || source=wifi_broker_platform.cpp
    [[ "$suite" != enrollment ]] || source=xiaomi_enrollment.cpp
    "$profdata" merge -sparse "$out/$suite.profraw" -o "$out/$suite.profdata"
    "$cov" report "$out/${suite}_test" -instr-profile="$out/$suite.profdata" \
      "$PWD/main/$source" > "$out/$suite-coverage.txt"
    "$cov" export "$out/${suite}_test" -instr-profile="$out/$suite.profdata" \
      "$PWD/main/$source" > "$out/$suite-coverage.json"
  done
  cat "$out/core-coverage.txt" "$out/nvs-coverage.txt" "$out/platform-coverage.txt" "$out/enrollment-coverage.txt" > "$out/coverage.txt"
  python3 - "$out/core-coverage.json" "$out/nvs-coverage.json" "$out/platform-coverage.json" "$out/enrollment-coverage.json" <<'PY'
import json, sys
for path in sys.argv[1:]:
    for entry in json.load(open(path))['data'][0]['files']:
        summary = entry['summary']
        print(f"{entry['filename'].rsplit('/', 1)[-1]}: "
              f"{summary['lines']['percent']:.2f}% lines; "
              f"{summary['branches']['percent']:.2f}% branches")
        assert summary['lines']['percent'] >= 80, entry['filename']
PY
fi
