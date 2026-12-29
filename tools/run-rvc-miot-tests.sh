#!/usr/bin/env bash
# Native RPC, queue and cloud tests. Temporary artifacts only, no sockets or device access.
set -euo pipefail
cd "$(dirname "$0")/.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
common=(-DMIOT_HOST_TEST -DMIOT_PRODUCT_MJSTG1=1 -DRVC_MIOT_RPC=1
        -I. -Imain -Irobot/main -I"$out" -Wall -Wextra -Werror -g)
if [[ ${1:-} == --sanitize ]]; then
  common+=(-fsanitize=address,undefined -fno-omit-frame-pointer)
fi
cat >"$out/esp_log.h" <<'LOG'
#include <stdio.h>
#define LOG_FORMAT(level, fmt) #level " (%u) %s: " fmt "\n"
#define esp_log_timestamp() 0u
#define esp_rom_printf(...) do { if (0) printf(__VA_ARGS__); } while (0)
LOG
cjson=($(pkg-config --cflags libcjson openssl))
libs=($(pkg-config --libs libcjson openssl))
for profile in readonly control cloud combined; do
  echo "MJSTG1 $profile"
  flags=("${common[@]}" "${cjson[@]}")
  if [[ $profile != readonly ]]; then flags+=(-DMIOT_UART_STATS=1); fi
  sources=(main/miot_protocol.c main/miot_lifecycle.c main/miot_uart.c main/xiaomi_policy.c
           robot/main/rvc_model.c robot/main/rvc_spec.c robot/main/robot_link.c)
  cpp=(products/mijia.vacuum.v2/lan_rpc.cpp tests/rvc_miot_rpc_test.cpp)
  case $profile in
    control) flags+=(-DRVC_MIOT_CONTROL=1 -DCONFIG_ENABLE_OTA_REQUESTOR=1) ;;
    cloud|combined)
      if [[ $profile == combined ]]; then flags+=(-DRVC_MIOT_CONTROL=1); fi
      flags+=(-DRVC_XIAOMI_CLOUD=1 -DCONFIG_ENABLE_OTA_REQUESTOR=1)
      sources+=(main/xiaomi_ots.c tests/support/base64_text.c)
      cpp+=(main/xiaomi_property_report.cpp main/xiaomi_event_report.cpp main/xiaomi_cloud_session.cpp)
      ;;
  esac
  objects=()
  for src in "${sources[@]}"; do
    obj="$out/${src##*/}.o"
    "${CC:-cc}" -std=c11 "${flags[@]}" -c "$src" -o "$obj"
    objects+=("$obj")
  done
  "${CXX:-c++}" -std=c++17 "${flags[@]}" "${cpp[@]}" "${objects[@]}" "${libs[@]}" -o "$out/$profile"
  "$out/$profile"
done
