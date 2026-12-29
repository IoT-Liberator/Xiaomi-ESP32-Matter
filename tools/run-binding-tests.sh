#!/usr/bin/env bash
# Compile the production callback adapter against the scripted host surface.
set -euo pipefail
cd "$(dirname "$0")/.."
if [[ -n ${BINDING_COVERAGE:-} ]]; then
  out=$BINDING_COVERAGE
  mkdir -p "$out"
else
  out=$(mktemp -d)
  trap 'rm -rf "$out"' EXIT
fi
for header in esp_matter.h esp_timer.h access/AccessControl.h app/{CommandHandler,ReadClient,InteractionModelEngine,server/Server,clusters/bindings/binding-table}.h \
    clusters/{BasicInformation,BridgedDeviceBasicInformation}/AttributeIds.h \
    clusters/{Pm25ConcentrationMeasurement,PowerSource}/Enums.h lib/support/CHIPMem.h; do
  mkdir -p "$out/$(dirname "$header")"
  touch "$out/$header"
done
flags=(-std=c++17 -Wall -Wextra -Werror -g -Imain -I"$out")
if [[ ${1:-} == --sanitize ]]; then
  flags+=(-fsanitize=address,undefined -fno-omit-frame-pointer)
fi
if [[ -n ${BINDING_COVERAGE:-} ]]; then flags+=(-fprofile-instr-generate -fcoverage-mapping); fi
"${CXX:-c++}" "${flags[@]}" tests/binding_client_test.cpp -o "$out/binding"
LLVM_PROFILE_FILE="$out/binding.profraw" "$out/binding"
"${CXX:-c++}" "${flags[@]}" tests/air_action_test.cpp -o "$out/command"
LLVM_PROFILE_FILE="$out/command.profraw" "$out/command"
