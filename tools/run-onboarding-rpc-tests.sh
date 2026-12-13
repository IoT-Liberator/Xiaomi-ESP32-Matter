#!/usr/bin/env bash
# Exercise the common request envelope in both application dispatchers, without sockets.
set -euo pipefail
cd "$(dirname "$0")/.."
out=${RPC_TEST_OUT:-build/host-tests/onboarding-rpc}
mkdir -p "$out"
flags=(-DMIOT_HOST_TEST -I. -Imain -Wall -Wextra -Werror -g)
if [[ ${1:-} == --sanitize ]]; then
  flags+=(-fsanitize=address,undefined -fno-omit-frame-pointer)
fi
cjson=($(pkg-config --cflags --libs libcjson))
crypto=($(pkg-config --libs openssl))
"${CC:-cc}" -std=c11 "${flags[@]}" -c main/xiaomi_policy.c -o "$out/xiaomi_policy.o"
"${CXX:-c++}" -std=c++17 "${flags[@]}" -o "$out/rvc_lan_rpc_test" \
  tests/rvc_lan_rpc_test.cpp products/mijia.vacuum.v2/lan_rpc.cpp "$out/xiaomi_policy.o" "${cjson[@]}"
"$out/rvc_lan_rpc_test"
diag=(-DMIOT_PRODUCT_MJSTG1=1 -DMIOT_UART_STATS=1 -Irobot/main)
"${CC:-cc}" -std=c11 "${flags[@]}" "${diag[@]}" -c main/miot_protocol.c -o "$out/uart_stats.o"
"${CC:-cc}" -std=c11 "${flags[@]}" "${diag[@]}" -c robot/main/rvc_spec.c -o "$out/rvc_spec.o"
"${CXX:-c++}" -std=c++17 "${flags[@]}" "${diag[@]}" -o "$out/rvc_uart_stats_test" \
  tests/rvc_lan_rpc_test.cpp products/mijia.vacuum.v2/lan_rpc.cpp "$out/xiaomi_policy.o" \
  "$out/uart_stats.o" "$out/rvc_spec.o" "${cjson[@]}"
"$out/rvc_uart_stats_test"
"${CC:-cc}" -std=c11 "${flags[@]}" -c main/miio_wire.c -o "$out/miio_wire.o" $(pkg-config --cflags openssl)
"${CC:-cc}" -std=c11 "${flags[@]}" -c main/favorite_speed.c -o "$out/favorite_speed.o"
"${CXX:-c++}" -std=c++17 "${flags[@]}" -o "$out/miio_rpc_test" tests/miio_rpc_test.cpp \
  main/xiaomi_rpc.cpp "$out/favorite_speed.o" "$out/miio_wire.o" "$out/xiaomi_policy.o" \
  "${crypto[@]}" "${cjson[@]}"
"$out/miio_rpc_test"
