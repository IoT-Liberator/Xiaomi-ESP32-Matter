#!/usr/bin/env bash
# The image for all five purifiers (docs/UNIFIED_IMAGE.md): how it finds its model, and the
# suites of the 3H and of every MCU update on code that chooses the model at the start. The other dialects are in
# tools/run-purifier-wire-tests.sh. $1: the images made by tests/mcu_signature_test.py.
set -euo pipefail
cd "$(dirname "$0")/.."
images=$1
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
flags=(-DMIOT_HOST_TEST -DPURIFIER_UNIFIED=1 -I. -Imain -Itests -std=c11 -Wall -Wextra -Werror -g)
if [[ ${2:-} == --sanitize ]]; then flags+=(-fsanitize=address,undefined -fno-omit-frame-pointer); fi
crypto=($(pkg-config --cflags --libs openssl))
engine=(main/mcu_link_miio.c main/miot_map_3h.c main/miot_uart.c main/miot_protocol.c main/miot_lifecycle.c)
curve=(main/autocurve_link.c main/autocurve_sync.c main/autocurve_switch.c main/autocurve_start.c
  main/autocurve_state.c main/boot_health_core.c)
model=tests/support/stm32_update/bootloader_model.c
update=(tests/support/stm32_update/flash_model.c main/stm32_update_store.c)
run() { # name, model, sources and flags
  local name=$1 id=$2
  shift 2
  "${CC:-cc}" "${flags[@]}" "-DTEST_ID=PURIFIER_ID_$id" -o "$out/$name.$id" "tests/$name.c" \
    tests/support/purifier_unified.c main/purifier_profile.c "$@" "${crypto[@]}" -lm
  if [[ $name == stm32_update_raw_test || $name == stm32_update_elite_test ]]; then
    "$out/$name.$id" "$images/signed.$(tr '[:upper:]' '[:lower:]' <<<"$id").bin" "$(cat "$images/point.hex")"
  else
    "$out/$name.$id"
  fi
}
jobs=()
start() { run "$@" & jobs+=($!); }
start miot_map_3h_test MB3 main/matter_bridge.c "${engine[@]}"
start matter_bridge_test MB3 main/matter_bridge.c "${engine[@]}"
start miot_ext_test MB3 -DMIOT_EXT_HOST_TEST main/miot_ext.c main/air_session.c main/air_wire.c main/air_sources.c main/matter_bridge.c "${engine[@]}"
start purifier_model_test MB3 -DPURIFIER_PM_MAX=600 main/purifier_model.c
start autocurve_link_test MB3 -DMIOT_EXT_HOST_TEST main/miot_ext.c main/air_session.c main/air_wire.c main/air_sources.c "${curve[@]}" "${engine[@]}"
start stm32_update_store_test MB3 "${update[@]}"
start stm32_update_sender_test MB3 "${update[@]}" $model main/stm32_update_sender.c
start stm32_update_link_test MB3 "${update[@]}" $model main/stm32_update_sender.c main/stm32_update_link.c
for id in MB5 VB4 ZA1; do
  start stm32_update_raw_test $id "${update[@]}" main/stm32_update_sender.c main/stm32_update_link.c
done
start stm32_update_elite_test MEB1 "${update[@]}" main/stm32_update_sender.c main/stm32_update_link.c
start purifier_select_test MB3 -Itests/support/purifier_select main/purifier_select.c
start purifier_particles_test MB3 -Itests/support/purifier_select main/purifier_particles.c
failed=0
for job in "${jobs[@]}"; do wait "$job" || failed=1; done
(( !failed ))
echo "PASS the unified image as each of the five purifiers"
