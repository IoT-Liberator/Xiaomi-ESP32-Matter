#!/usr/bin/env bash
# Synthetic host checks. The HTTP fixture uses loopback only.
set -euo pipefail
cd "$(dirname "$0")/../.."
work=$(mktemp -d "${TMPDIR:-/tmp}/rvc-ota.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
common=(-I. -Imain -Irobot/main -Irobot/tests -DMIOT_HOST_TEST -DMIOT_PRODUCT_MJSTG1=1
        -DRVC_BENCH_J1=0 -Wall -Wextra -Werror -g "-fsanitize=address,undefined" -fno-omit-frame-pointer)
read -r -a openssl_inc <<<"$(pkg-config --cflags openssl)"
read -r -a openssl_lib <<<"$(pkg-config --libs openssl)"
cc=${CC:-cc}
cxx=${CXX:-c++}
"$cc" "${common[@]}" -std=c11 "${openssl_inc[@]}" \
  -include robot/tests/rvc_ota_boot_host.h -include robot/tests/rvc_ota_stock_fixture.h \
  -c main/boot_health.c -o "$work/boot.o"
"$cc" "${common[@]}" -std=c11 -c main/boot_health_core.c -o "$work/core.o"
"$cxx" "${common[@]}" -DRVC_OTA_HOST_TEST -std=c++17 "${openssl_inc[@]}" \
  robot/tests/test_rvc_ota.cpp robot/main/rvc_ota.cpp "$work/boot.o" "$work/core.o" \
  "${openssl_lib[@]}" -o "$work/trial"
"$work/trial"
"$cxx" "${common[@]}" -std=c++17 robot/tests/test_rvc_ota_requestor.cpp -o "$work/requestor"
"$work/requestor"
"$cxx" "${common[@]}" -std=c++17 -pthread tests/xiaomi_http_test.cpp main/xiaomi_http.cpp \
  -o "$work/http"
"$work/http"
