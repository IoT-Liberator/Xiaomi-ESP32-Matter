#!/usr/bin/env bash
# Operating Profiles uses the pinned CHIP TLV codec directly.
set -euo pipefail
cd "$(dirname "$0")/.."
sdk=${THREEH_CHIP_SDK:-${ESP_MATTER_PATH:?Set THREEH_CHIP_SDK or ESP_MATTER_PATH}/connectedhomeip/connectedhomeip}
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
flags=(-Os -g -ffunction-sections -fdata-sections -Imain)
if [[ ${1:-} == --sanitize ]]; then
  flags+=(-fsanitize=address,undefined -fno-omit-frame-pointer)
fi
link=(-Wl,--gc-sections)
if [[ $(uname -s) == Darwin ]]; then link=(-Wl,-dead_strip); fi
for source in autocurve_state boot_health_core; do
  "${CC:-cc}" "${flags[@]}" -std=c11 -c "main/$source.c" -o "$out/$source.o"
done
flags+=(-std=c++17 -DCHIP_SYSTEM_CONFIG_USE_SOCKETS=1 -isystem "$sdk/src" -isystem "$sdk/src/include"
        -isystem "$sdk/third_party/nlassert/repo/include" -isystem "$sdk/third_party/nlio/repo/include")
for source in core/TLVReader core/TLVWriter support/BufferWriter; do
  "${CXX:-c++}" "${flags[@]}" -c "$sdk/src/lib/$source.cpp" -o "$out/${source##*/}.o"
done
"${CXX:-c++}" "${flags[@]}" -Wall -Wextra -Werror tests/operating_commands_test.cpp "$out/"*.o "${link[@]}" -o "$out/commands"
"$out/commands"
