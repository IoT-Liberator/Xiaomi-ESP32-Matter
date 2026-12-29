#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
out=build/host-tests/xiaomi
mkdir -p "$out"
flags=(-I. -Imain -Wall -Wextra -Werror -g)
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
cxx=${CXX:-c++}
cjson_cflags=($(pkg-config --cflags libcjson))
libs=($(pkg-config --libs libcjson openssl))
"$cc" "${flags[@]}" $(pkg-config --cflags openssl) -std=c11 -c tests/support/base64_text.c -o "$out/base64_text.o"
for source in xiaomi_ots xiaomi_factory xiaomi_policy; do
  "$cc" "${flags[@]}" "${cjson_cflags[@]}" -std=c11 -c "main/$source.c" -o "$out/$source.o"
done
"$cc" "${flags[@]}" $(pkg-config --cflags openssl) -std=c11 tests/xiaomi_ots_test.c \
  "$out/xiaomi_ots.o" "$out/base64_text.o" "$out/xiaomi_factory.o" "${libs[@]}" -o "$out/ots_test"
LLVM_PROFILE_FILE="$out/ots.profraw" "$out/ots_test"
"$cxx" "${flags[@]}" "${cjson_cflags[@]}" -std=c++17 tests/xiaomi_cloud_session_test.cpp \
  main/xiaomi_cloud_session.cpp "$out/xiaomi_ots.o" "$out/base64_text.o" "$out/xiaomi_policy.o" \
  "${libs[@]}" -o "$out/session_test"
LLVM_PROFILE_FILE="$out/session.profraw" "$out/session_test"
"$cxx" "${flags[@]}" -std=c++17 -pthread tests/xiaomi_cloud_job_test.cpp -o "$out/job_test"
LLVM_PROFILE_FILE="$out/job.profraw" "$out/job_test"
"$cxx" "${flags[@]}" "${cjson_cflags[@]}" -std=c++17 tests/xiaomi_property_report_test.cpp main/xiaomi_property_report.cpp "${libs[@]}" -o "$out/report_test"
LLVM_PROFILE_FILE="$out/report.profraw" "$out/report_test"
"$cxx" "${flags[@]}" "${cjson_cflags[@]}" -std=c++17 -pthread tests/xiaomi_event_report_test.cpp main/xiaomi_event_report.cpp main/xiaomi_property_report.cpp "${libs[@]}" -o "$out/event_test"
LLVM_PROFILE_FILE="$out/event.profraw" "$out/event_test"
if (( coverage )); then
  if command -v xcrun >/dev/null; then
    profdata=$(xcrun --find llvm-profdata)
    cov=$(xcrun --find llvm-cov)
  else
    profdata=llvm-profdata
    cov=llvm-cov
  fi
  "$profdata" merge -sparse "$out/ots.profraw" "$out/session.profraw" "$out/job.profraw" "$out/report.profraw" "$out/event.profraw" -o "$out/cloud.profdata"
  sources=("$PWD/main/xiaomi_ots.c" "$PWD/main/xiaomi_factory.c" "$PWD/main/xiaomi_cloud_session.cpp" "$PWD/main/xiaomi_cloud_job.h" "$PWD/main/xiaomi_property_report.cpp" "$PWD/main/xiaomi_event_report.cpp")
  "$cov" report "$out/ots_test" -object "$out/session_test" -object "$out/job_test" -object "$out/report_test" -object "$out/event_test" -instr-profile="$out/cloud.profdata" "${sources[@]}" | tee "$out/coverage.txt"
  "$cov" export "$out/ots_test" -object "$out/session_test" -object "$out/job_test" -object "$out/report_test" -object "$out/event_test" -instr-profile="$out/cloud.profdata" "${sources[@]}" > "$out/coverage.json"
  python3 - "$out/coverage.json" <<'PY'
import json,sys
for entry in json.load(open(sys.argv[1]))['data'][0]['files']:
    assert entry['summary']['lines']['percent'] >= 80, entry['filename']
PY
fi
