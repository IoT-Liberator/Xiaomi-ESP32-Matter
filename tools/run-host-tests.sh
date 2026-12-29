#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
coverage=0
sanitizers=0
for arg in "$@"; do
  case "$arg" in
    --coverage) coverage=1 ;;
    --sanitize) sanitizers=1 ;;
    *) echo "Usage: $0 [--coverage] [--sanitize]" >&2; exit 2 ;;
  esac
done
source tools/host-compilers.sh
if [[ -n ${THREEH_CHIP_SDK:-${ESP_MATTER_PATH:-}} ]]; then
  if (( sanitizers )); then
    bash tools/run-operating-tests.sh --sanitize
  else
    bash tools/run-operating-tests.sh
  fi
fi
if (( coverage )); then export WIRE_COVERAGE=build/host-tests/wire; fi
if (( sanitizers )); then
  bash tools/run-binding-tests.sh --sanitize
  bash tools/run-purifier-wire-tests.sh --sanitize
else
  bash tools/run-binding-tests.sh
  bash tools/run-purifier-wire-tests.sh
fi
host_cc=${CC:-cc}
flags=(-DMIOT_HOST_TEST -I. -Imain -std=c11 -Wall -Wextra -Werror -g)
if (( coverage )); then flags+=(-fprofile-instr-generate -fcoverage-mapping); fi
if (( sanitizers )); then flags+=(-fsanitize=address,undefined -fno-omit-frame-pointer); fi
python3 -m unittest discover -s tests -p "release_policy_test.py"
python3 -m unittest discover -s tests -p "mcu_link_cmake_test.py"
python3 -m unittest discover -s tests -p "build_stage_test.py"
python3 -m unittest discover -s tests -p "sdk_patch_test.py"
python3 -m unittest discover -s tests -p "size_budget_test.py"
python3 -m unittest discover -s tests -p "matter_clusters_test.py"
python3 -m unittest discover -s tests -p "check_sdkconfig_test.py"
python3 -m unittest discover -s tests -p "printf_format_test.py"
python3 -m unittest discover -s tests -p "storage_access_test.py"
python3 -m unittest discover -s tests -p "storage_layout_test.py"
python3 -m unittest discover -s tests -p "nvs_sizing_test.py"
python3 -m unittest discover -s tests -p "common_attestation_test.py"
python3 -m unittest discover -s tests -p "factory_data_test.py"
python3 -m unittest discover -s tests -p "dev_enrollment_test.py"
./tools/run-xiaomi-tests.sh "$@"
./tools/run-wifi-broker-tests.sh "$@"
./tools/run-ble-tests.sh "$@"
out=build/host-tests
mkdir -p "$out"
"$host_cc" "${flags[@]}" -o "$out/air_session_test" tests/air_session_test.c \
  main/air_session.c main/air_wire.c main/air_sources.c
LLVM_PROFILE_FILE="$out/air.profraw" "$out/air_session_test"
"$host_cc" "${flags[@]}" -o "$out/decimal64_test" tests/decimal64_test.c
# The storage map with a fake partition and NVS API.
"$host_cc" "${flags[@]}" -Itests/support/storage_map -o "$out/storage_map_test" \
  tests/storage_map_test.c main/storage_map.c main/matter_storage_guard.c main/matter_store_rule.c
LLVM_PROFILE_FILE="$out/storage_map.profraw" "$out/storage_map_test"
# The reader of the stock firmware's settings in `minvs`, on synthetic logs.
"$host_cc" "${flags[@]}" -o "$out/stock_records_test" tests/stock_records_test.c main/stock_records.c
LLVM_PROFILE_FILE="$out/stock_records.profraw" "$out/stock_records_test"
LLVM_PROFILE_FILE="$out/decimal64.profraw" "$out/decimal64_test"
"$host_cc" "${flags[@]}" -o "$out/miot_uart_parser_test" tests/miot_uart_parser_test.c main/miot_protocol.c main/miot_lifecycle.c -lm
LLVM_PROFILE_FILE="$out/parser.profraw" "$out/miot_uart_parser_test"
# The purifier's Wind feature and Identify (main/matter_fan_map.h).
"$host_cc" "${flags[@]}" -o "$out/matter_fan_map_test" tests/matter_fan_map_test.c main/matter_fan_map.c
LLVM_PROFILE_FILE="$out/fan_map.profraw" "$out/matter_fan_map_test"
# A free favorite speed written over MIIO, to the nearest of the MCU's 15 (main/favorite_speed.h).
"$host_cc" "${flags[@]}" -o "$out/favorite_speed_test" tests/favorite_speed_test.c main/favorite_speed.c
LLVM_PROFILE_FILE="$out/favorite_speed.profraw" "$out/favorite_speed_test"
"$host_cc" "${flags[@]}" -o "$out/update_progress_test" tests/update_progress_test.c main/update_progress.c
LLVM_PROFILE_FILE="$out/update_progress.profraw" "$out/update_progress_test"
"$host_cc" "${flags[@]}" -o "$out/miot_map_3h_test" tests/miot_map_3h_test.c \
  main/matter_bridge.c main/mcu_link_miio.c main/miot_map_3h.c main/miot_uart.c main/miot_protocol.c main/miot_lifecycle.c -lm
LLVM_PROFILE_FILE="$out/map.profraw" "$out/miot_map_3h_test"
# Which services each state of the unit needs (docs/SERVICE_LIFECYCLE.md).
"$host_cc" "${flags[@]}" -o "$out/service_plan_test" tests/service_plan_test.c main/service_plan.c
LLVM_PROFILE_FILE="$out/service_plan.profraw" "$out/service_plan_test"
"$host_cc" "${flags[@]}" -o "$out/device_state_test" tests/device_state_test.c main/device_state.c main/service_plan.c
LLVM_PROFILE_FILE="$out/device_state.profraw" "$out/device_state_test"
"$host_cc" "${flags[@]}" -o "$out/service_manager_test" tests/service_manager_test.c main/service_manager.c main/service_plan.c
LLVM_PROFILE_FILE="$out/service_manager.profraw" "$out/service_manager_test"
"$host_cc" "${flags[@]}" -DMIOT_EXT_HOST_TEST -DPURIFIER_PM_MAX=1000 -o "$out/miot_ext_test" tests/miot_ext_test.c \
  main/miot_ext.c main/air_session.c main/air_wire.c main/air_sources.c main/mcu_link_miio.c main/matter_bridge.c main/miot_map_3h.c main/miot_uart.c main/miot_protocol.c main/miot_lifecycle.c -lm
LLVM_PROFILE_FILE="$out/ext.profraw" "$out/miot_ext_test"
"$host_cc" "${flags[@]}" \
  -DCONFIG_APP_SNTP_DHCP4_ENABLE=1 -DCONFIG_APP_SNTP_DHCP6_ENABLE=1 \
  -DCONFIG_APP_SNTP_DHCP_TIMEOUT_MS=1000 -DCONFIG_APP_SNTP_SMOOTH_SYNC=1 \
  -DCONFIG_APP_SNTP_FALLBACK_SERVER_1=\"0.pool.ntp.org\" \
  -DCONFIG_APP_SNTP_FALLBACK_SERVER_2=\"1.pool.ntp.org\" \
  -DCONFIG_APP_SNTP_FALLBACK_SERVER_3=\"2.pool.ntp.org\" -DCONFIG_SNTP_MAX_SERVERS=3 \
  -Icomponents/time_sntp -o "$out/time_sntp_test" \
  components/time_sntp/test/test_time_sntp.c components/time_sntp/time_sntp.c
LLVM_PROFILE_FILE="$out/time.profraw" "$out/time_sntp_test"
# DHCP and smoothing switched off: absent from sdkconfig.h, as ESP-IDF writes a bool that is off.
"$host_cc" "${flags[@]}" -DTIME_SNTP_TEST_CONFIG_OFF -DCONFIG_APP_SNTP_DHCP_TIMEOUT_MS=1000 \
  -DCONFIG_APP_SNTP_FALLBACK_SERVER_1=\"0.pool.ntp.org\" \
  -DCONFIG_APP_SNTP_FALLBACK_SERVER_2=\"1.pool.ntp.org\" \
  -DCONFIG_APP_SNTP_FALLBACK_SERVER_3=\"2.pool.ntp.org\" -DCONFIG_SNTP_MAX_SERVERS=3 \
  -Icomponents/time_sntp -o "$out/time_sntp_off_test" \
  components/time_sntp/test/test_time_sntp.c components/time_sntp/time_sntp.c
LLVM_PROFILE_FILE="$out/time_off.profraw" "$out/time_sntp_off_test"
"$host_cc" "${flags[@]}" -o "$out/matter_bridge_test" tests/matter_bridge_test.c \
  main/matter_bridge.c main/mcu_link_miio.c main/miot_map_3h.c main/miot_uart.c main/miot_protocol.c main/miot_lifecycle.c -lm
LLVM_PROFILE_FILE="$out/bridge.profraw" "$out/matter_bridge_test"
"$host_cc" "${flags[@]}" -o "$out/purifier_model_test" tests/purifier_model_test.c \
  main/purifier_model.c -lm
LLVM_PROFILE_FILE="$out/model.profraw" "$out/purifier_model_test"
"$host_cc" "${flags[@]}" -o "$out/miot_lifecycle_test" tests/miot_lifecycle_test.c main/miot_lifecycle.c
LLVM_PROFILE_FILE="$out/lifecycle.profraw" "$out/miot_lifecycle_test"
# The arm step of the vendor commands that reset the unit or reveal its LAN token.
"$host_cc" "${flags[@]}" -o "$out/admin_arm_test" tests/admin_arm_test.c main/admin_arm.c
LLVM_PROFILE_FILE="$out/admin_arm.profraw" "$out/admin_arm_test"
crypto_flags=($(pkg-config --cflags --libs openssl))
# The persistent state of the Auto and Sleep curve profiles (docs/AUTO_CURVE.md).
"$host_cc" "${flags[@]}" -o "$out/autocurve_state_test" tests/autocurve_state_test.c \
  main/autocurve_state.c main/boot_health_core.c
LLVM_PROFILE_FILE="$out/autocurve.profraw" "$out/autocurve_state_test"
"$host_cc" "${flags[@]}" -Itests/support/factory_record -Itests/support/storage_map \
  -o "$out/autocurve_store_test" tests/autocurve_store_test.c main/autocurve_store.c \
  main/autocurve_state.c main/boot_health_core.c main/storage_map.c \
  tests/support/factory_record/fake_nvs.c tests/support/storage_map/nvs_flash_stub.c
LLVM_PROFILE_FILE="$out/autocurve_store.profraw" "$out/autocurve_store_test"
"$host_cc" "${flags[@]}" -o "$out/autocurve_matter_test" tests/autocurve_matter_test.c \
  main/autocurve_matter.c main/autocurve_state.c main/boot_health_core.c
LLVM_PROFILE_FILE="$out/autocurve_matter.profraw" "$out/autocurve_matter_test"
"$host_cc" "${flags[@]}" -o "$out/autocurve_safe_test" tests/autocurve_safe_test.c \
  main/autocurve_safe.c main/boot_health_core.c
LLVM_PROFILE_FILE="$out/autocurve_safe.profraw" "$out/autocurve_safe_test"
"$host_cc" "${flags[@]}" -o "$out/autocurve_sync_test" tests/autocurve_sync_test.c \
  main/autocurve_sync.c main/autocurve_state.c main/boot_health_core.c
LLVM_PROFILE_FILE="$out/autocurve_sync.profraw" "$out/autocurve_sync_test"
"$host_cc" "${flags[@]}" -o "$out/autocurve_switch_test" tests/autocurve_switch_test.c \
  main/autocurve_switch.c main/autocurve_sync.c main/autocurve_state.c main/boot_health_core.c
LLVM_PROFILE_FILE="$out/autocurve_switch.profraw" "$out/autocurve_switch_test"
"$host_cc" "${flags[@]}" -o "$out/autocurve_start_test" tests/autocurve_start_test.c \
  main/autocurve_start.c main/autocurve_sync.c main/autocurve_state.c main/boot_health_core.c
LLVM_PROFILE_FILE="$out/autocurve_start.profraw" "$out/autocurve_start_test"
# The curve over service 91 (docs/MIIO_EXTENSIONS.md section 5): autocurve_link through the MIIO
# engine with a scripted MCU.
"$host_cc" "${flags[@]}" -DMIOT_EXT_HOST_TEST -o "$out/autocurve_link_test" tests/autocurve_link_test.c \
  main/autocurve_link.c main/autocurve_sync.c main/autocurve_switch.c main/autocurve_start.c \
  main/autocurve_state.c main/boot_health_core.c main/miot_ext.c main/air_session.c main/air_wire.c main/air_sources.c main/mcu_link_miio.c \
  main/miot_map_3h.c main/miot_uart.c main/miot_protocol.c main/miot_lifecycle.c -lm
LLVM_PROFILE_FILE="$out/autocurve_link.profraw" "$out/autocurve_link_test"
"$host_cc" "${flags[@]}" -o "$out/ota_identity_test" -Itests/support/ota_identity tests/ota_identity_test.c tests/support/ota_identity_storage.c main/ota_identity.c main/xiaomi_policy.c
LLVM_PROFILE_FILE="$out/identity.profraw" "$out/ota_identity_test"
# app_main() with the application's own boot health check, on a model unit.
"$host_cc" "${flags[@]}" -DBOOT_HEALTH_HOST_TEST -Itests/support/ota_identity -o "$out/boot_health_test" tests/boot_health_test.c \
  main/app_main.c products/zhimi.airpurifier.mb3/application.c main/boot_health.c main/boot_health_core.c main/update_progress.c "${crypto_flags[@]}"
LLVM_PROFILE_FILE="$out/boot_health.profraw" "$out/boot_health_test"
# The journal kept across software restarts (main/diag_journal.c), its core without the ESP glue.
"$host_cc" "${flags[@]}" -DMIOT_HOST_TEST -o "$out/diag_journal_test" tests/diag_journal_test.c main/diag_journal.c
LLVM_PROFILE_FILE="$out/diag_journal.profraw" "$out/diag_journal_test"
# The factory data (docs/FACTORY_DATA.md): the payload encoders against the SDK's vectors, the
# entropy bracket against a model of the platform, and the record on the storage map with a
# key-value store that loses power before any write.
"$host_cc" "${flags[@]}" -o "$out/onboarding_payload_test" tests/onboarding_payload_test.c main/onboarding_payload.c
LLVM_PROFILE_FILE="$out/onboarding.profraw" "$out/onboarding_payload_test"
"$host_cc" "${flags[@]}" -o "$out/factory_entropy_test" tests/factory_entropy_test.c main/factory_entropy.c
LLVM_PROFILE_FILE="$out/factory_entropy.profraw" "$out/factory_entropy_test"
"$host_cc" "${flags[@]}" -Itests/support/factory_record -Itests/support/storage_map -o "$out/factory_record_test" \
  tests/factory_record_test.c tests/support/factory_record/fake_nvs.c tests/support/storage_map/nvs_flash_stub.c \
  main/factory_record.c tests/support/base64_text.c main/onboarding_payload.c main/boot_health_core.c main/storage_map.c "${crypto_flags[@]}"
LLVM_PROFILE_FILE="$out/factory_record.profraw" "$out/factory_record_test"
"$host_cc" "${flags[@]}" -o "$out/miio_wire_test" tests/miio_wire_test.c main/miio_wire.c "${crypto_flags[@]}"
LLVM_PROFILE_FILE="$out/miio.profraw" "$out/miio_wire_test"
"$host_cc" "${flags[@]}" -o "$out/xiaomi_policy_test" tests/xiaomi_policy_test.c main/xiaomi_policy.c
LLVM_PROFILE_FILE="$out/xiaomi.profraw" "$out/xiaomi_policy_test"
# Test the 3H MCU image store with simulated NOR flash and power cuts. Exercise
# the sender and boot status against a model of the controller bootloader.
# See docs/MCU_UPDATE.md for the protocol and sim/cortexsim/README.md for the simulated MCU.
"$host_cc" "${flags[@]}" -Itests -c tests/support/stm32_update/flash_model.c -o "$out/flash_model.o" $(pkg-config --cflags openssl)
"$host_cc" "${flags[@]}" -c main/stm32_update_store.c -o "$out/stm32_update_store.o" $(pkg-config --cflags openssl)
"$host_cc" "${flags[@]}" -Itests -o "$out/stm32_update_store_test" tests/stm32_update_store_test.c \
  "$out/flash_model.o" "$out/stm32_update_store.o" "${crypto_flags[@]}"
LLVM_PROFILE_FILE="$out/stm32_store.profraw" "$out/stm32_update_store_test"
# The signing tool of the MCU firmware, and its signature checked by the store's own code.
MCU_SIGNATURE_OUT="$out/mcu-signature" python3 -m unittest discover -s tests -p "mcu_signature_test.py"
LLVM_PROFILE_FILE="$out/stm32_store_tool.profraw" "$out/stm32_update_store_test" \
  "$out/mcu-signature/signed.slot.bin" "$(cat "$out/mcu-signature/point.hex")"
"$host_cc" "${flags[@]}" -Itests -o "$out/stm32_update_sender_test" tests/stm32_update_sender_test.c \
  tests/support/stm32_update/bootloader_model.c main/stm32_update_sender.c \
  "$out/flash_model.o" "$out/stm32_update_store.o" "${crypto_flags[@]}"
LLVM_PROFILE_FILE="$out/stm32_sender.profraw" "$out/stm32_update_sender_test"
# The owner of the UART's steps, from the store to the MCU on MIIO (the bootloader model), and what
# the MCU reports after the transfer.
"$host_cc" "${flags[@]}" -Itests -o "$out/stm32_update_link_test" \
  tests/stm32_update_link_test.c tests/support/stm32_update/bootloader_model.c main/stm32_update_link.c \
  main/stm32_update_sender.c "$out/flash_model.o" "$out/stm32_update_store.o" "${crypto_flags[@]}" -lm
LLVM_PROFILE_FILE="$out/stm32_link.profraw" "$out/stm32_update_link_test"
# Store, sender and bootloader model of 4, 4 Pro and Smartmi, and images of the signing tool.
for profile in mb5 vb4 za1; do
  define=$(tr '[:lower:]' '[:upper:]' <<<"$profile")
  "$host_cc" "${flags[@]}" "-DPURIFIER_$define=1" "-DTEST_ID=PURIFIER_ID_$define" -Itests \
    -o "$out/stm32_update_raw_$profile" tests/stm32_update_raw_test.c \
    tests/support/stm32_update/flash_model.c main/stm32_update_store.c main/stm32_update_sender.c main/stm32_update_link.c \
    $(pkg-config --cflags openssl) "${crypto_flags[@]}"
  LLVM_PROFILE_FILE="$out/stm32_raw_$profile.profraw" "$out/stm32_update_raw_$profile" \
    "$out/mcu-signature/signed.$profile.bin" "$(cat "$out/mcu-signature/point.hex")"
done
# The Elite, whose application takes the file.
"$host_cc" "${flags[@]}" -DPURIFIER_MEB1=1 -Itests -o "$out/stm32_update_elite_test" tests/stm32_update_elite_test.c \
  tests/support/stm32_update/flash_model.c main/stm32_update_store.c main/stm32_update_sender.c main/stm32_update_link.c \
  $(pkg-config --cflags openssl) "${crypto_flags[@]}"
LLVM_PROFILE_FILE="$out/stm32_elite.profraw" "$out/stm32_update_elite_test" \
  "$out/mcu-signature/signed.meb1.bin" "$(cat "$out/mcu-signature/point.hex")"
# The same on the image that chooses its model at the start.
if (( sanitizers )); then
  bash tools/run-unified-tests.sh "$out/mcu-signature" --sanitize
else
  bash tools/run-unified-tests.sh "$out/mcu-signature"
fi
# The task that owns the UART, on a model of the driver's buffer and event queue.
"$host_cc" "${flags[@]}" -Itests/support/mcu_port -o "$out/mcu_port_test" tests/mcu_port_test.c
LLVM_PROFILE_FILE="$out/mcu_port.profraw" "$out/mcu_port_test"
cpp_flags=(${flags[@]/-std=c11/-std=c++17})
# Run the update job against the signed 4 Pro fixture and scripted ACK timing.
job_objects=()
for src in purifier_profile stm32_update_store stm32_update_sender stm32_update_link; do
  "$host_cc" "${flags[@]}" -DPURIFIER_UNIFIED=1 $(pkg-config --cflags openssl) \
    -c "main/$src.c" -o "$out/job_$src.o"
  job_objects+=("$out/job_$src.o")
done
"${CXX:-c++}" "${cpp_flags[@]}" -DPURIFIER_UNIFIED=1 -Itests -Itests/support/mcu_port \
  '-DMCU_RELEASE="1.2.3"' '-DMCU_RELEASE_URL="http://127.0.0.1"' -o "$out/stm32_update_job_test" \
  tests/stm32_update_job_test.cpp main/stm32_update_job.cpp "${job_objects[@]}" \
  "$out/flash_model.o" "${crypto_flags[@]}"
LLVM_PROFILE_FILE="$out/stm32_job.profraw" "$out/stm32_update_job_test" \
  "$out/mcu-signature/signed.vb4.bin" "$out/mcu-signature/point.hex"
# The controller firmware that the application brings by itself.
"$host_cc" "${flags[@]}" '-DMCU_RELEASE="1.2.3"' -Itests -Itests/support/purifier_select -o "$out/mcu_auto_test" tests/mcu_auto_test.c main/mcu_auto.c main/xiaomi_policy.c
LLVM_PROFILE_FILE="$out/mcu_auto.profraw" "$out/mcu_auto_test"
# The download into the store: the firmware's HTTP reader against a server on the loopback address.
"${CXX:-c++}" "${cpp_flags[@]}" -Itests '-DMCU_RELEASE="1.2.3"' -pthread -o "$out/stm32_update_fetch_test" tests/stm32_update_fetch_test.cpp \
  main/stm32_update_fetch.cpp main/xiaomi_http.cpp "$out/flash_model.o" "$out/stm32_update_store.o" "${crypto_flags[@]}"
LLVM_PROFILE_FILE="$out/stm32_fetch.profraw" "$out/stm32_update_fetch_test"
"${CXX:-c++}" "${cpp_flags[@]}" -pthread -o "$out/xiaomi_http_test" tests/xiaomi_http_test.cpp main/xiaomi_http.cpp
LLVM_PROFILE_FILE="$out/http.profraw" "$out/xiaomi_http_test"
"$host_cc" "${flags[@]}" -c -o "$out/update_progress.o" main/update_progress.c
"${CXX:-c++}" "${cpp_flags[@]}" -o "$out/matter_ota_test" tests/matter_ota_test.cpp "$out/update_progress.o"
LLVM_PROFILE_FILE="$out/ota.profraw" "$out/matter_ota_test"
"$host_cc" "${flags[@]}" -c main/purifier_model.c -o "$out/purifier_automation_model.o"
"${CXX:-c++}" "${cpp_flags[@]}" -o "$out/purifier_automation_test" tests/purifier_automation_test.cpp main/purifier_automation.cpp "$out/purifier_automation_model.o" -lm
LLVM_PROFILE_FILE="$out/automation.profraw" "$out/purifier_automation_test"
cjson_flags=($(pkg-config --cflags --libs libcjson))
"$host_cc" "${flags[@]}" -c main/miio_wire.c -o "$out/miio_wire_rpc.o" $(pkg-config --cflags openssl)
"$host_cc" "${flags[@]}" -c main/xiaomi_policy.c -o "$out/xiaomi_policy_rpc.o"
"$host_cc" "${flags[@]}" -c main/favorite_speed.c -o "$out/favorite_speed_rpc.o"
"${CXX:-c++}" "${cpp_flags[@]}" -o "$out/miio_rpc_test" tests/miio_rpc_test.cpp main/xiaomi_rpc.cpp \
  "$out/favorite_speed_rpc.o" "$out/miio_wire_rpc.o" "$out/xiaomi_policy_rpc.o" "${crypto_flags[@]}" "${cjson_flags[@]}"
LLVM_PROFILE_FILE="$out/rpc.profraw" "$out/miio_rpc_test"
# The firmware's nothrow `new` (main/nothrow_new.cpp), built without exceptions as the firmware is.
"${CXX:-c++}" "${cpp_flags[@]}" -fno-exceptions -o "$out/nothrow_new_test" tests/nothrow_new_test.cpp \
  main/nothrow_new.cpp
# An impossible size must come back as nullptr: under the sanitizer that needs allocator_may_return_null.
ASAN_OPTIONS="${ASAN_OPTIONS:+$ASAN_OPTIONS:}allocator_may_return_null=1" "$out/nothrow_new_test"
# tools/matter-onboarding.py against the firmware's codec, replay rules and dispatcher on the
# loopback address (tests/miio_lan_loopback.cpp). Nothing leaves the host.
"$host_cc" "${flags[@]}" -c main/onboarding_payload.c -o "$out/onboarding_payload_rpc.o"
"${CXX:-c++}" "${cpp_flags[@]}" -Itests -o "$out/miio_lan_loopback" tests/miio_lan_loopback.cpp main/xiaomi_rpc.cpp "$out/favorite_speed_rpc.o" \
  "$out/miio_wire_rpc.o" "$out/xiaomi_policy_rpc.o" "$out/onboarding_payload_rpc.o" "${crypto_flags[@]}" "${cjson_flags[@]}"
MIIO_LOOPBACK="$PWD/$out/miio_lan_loopback" LLVM_PROFILE_FILE="$out/loopback-%p.profraw" \
  python3 -m unittest discover -s tests -p "matter_onboarding_client_test.py"


if (( coverage )); then
  if command -v xcrun >/dev/null; then
    profdata=$(xcrun --find llvm-profdata)
    cov=$(xcrun --find llvm-cov)
  else
    profdata=llvm-profdata
    cov=llvm-cov
  fi
  "$profdata" merge -sparse "$out/air.profraw" "$out"/wire/*.profraw "$out/parser.profraw" "$out/map.profraw" "$out/bridge.profraw" "$out/model.profraw" "$out/lifecycle.profraw" "$out/admin_arm.profraw" "$out/autocurve.profraw" "$out/autocurve_store.profraw" "$out/autocurve_matter.profraw" "$out/autocurve_safe.profraw" "$out/autocurve_sync.profraw" "$out/autocurve_switch.profraw" "$out/autocurve_start.profraw" \
    "$out/autocurve_link.profraw" "$out/ext.profraw" "$out/service_plan.profraw" "$out/device_state.profraw" "$out/service_manager.profraw" "$out/update_progress.profraw" \
    "$out/time.profraw" "$out/time_off.profraw" "$out/miio.profraw" "$out/xiaomi.profraw" "$out/http.profraw" "$out/rpc.profraw" "$out/identity.profraw" "$out/ota.profraw" "$out/automation.profraw" "$out/storage_map.profraw" "$out/boot_health.profraw" "$out/onboarding.profraw" "$out/factory_entropy.profraw" "$out/factory_record.profraw" "$out/stm32_store.profraw" "$out/stm32_sender.profraw" "$out/stm32_fetch.profraw" "$out/mcu_auto.profraw" "$out/stm32_link.profraw" "$out/stock_records.profraw" "$out/fan_map.profraw" "$out/favorite_speed.profraw" -o "$out/miot.profdata"
  wire=(-object "$out/air_session_test")
  for profile in MEB1 MB5 VB4 ZA1; do wire+=(-object "$out/wire/$profile"); done
  sources=("$PWD/main/air_session.c" "$PWD/main/air_wire.c" "$PWD/main/air_sources.c" "$PWD/main/miot_protocol.c" "$PWD/main/miot_map_3h.c" "$PWD/main/matter_bridge.c" "$PWD/main/purifier_model.c" "$PWD/main/miot_lifecycle.c" "$PWD/main/admin_arm.c" "$PWD/main/autocurve_state.c" "$PWD/main/autocurve_store.c" "$PWD/main/autocurve_matter.c" "$PWD/main/autocurve_safe.c" "$PWD/main/autocurve_sync.c" "$PWD/main/autocurve_switch.c" "$PWD/main/autocurve_start.c" "$PWD/components/time_sntp/time_sntp.c" "$PWD/main/miio_wire.c" "$PWD/main/xiaomi_policy.c" "$PWD/main/xiaomi_http.cpp" "$PWD/main/ota_identity.c" "$PWD/main/app_main.c" "$PWD/products/zhimi.airpurifier.mb3/application.c" "$PWD/main/matter_ota.cpp" "$PWD/main/purifier_automation.cpp" "$PWD/main/storage_map.c" "$PWD/main/matter_storage_guard.c" "$PWD/main/boot_health.c" "$PWD/main/boot_health_core.c" "$PWD/main/onboarding_payload.c" "$PWD/main/factory_entropy.c" "$PWD/main/factory_record.c" "$PWD/main/stm32_update_store.c" "$PWD/main/stm32_update_sender.c" "$PWD/main/stm32_update_fetch.cpp" "$PWD/main/mcu_auto.c" "$PWD/main/stm32_update_link.c" "$PWD/main/stock_records.c" "$PWD/main/update_progress.c")
  "$cov" report "$out/miot_uart_parser_test" "${wire[@]}" -object "$out/miot_map_3h_test" -object "$out/matter_bridge_test" -object "$out/purifier_model_test" -object "$out/miot_lifecycle_test" -object "$out/admin_arm_test" -object "$out/autocurve_state_test" -object "$out/autocurve_store_test" -object "$out/autocurve_matter_test" -object "$out/autocurve_safe_test" -object "$out/autocurve_sync_test" -object "$out/autocurve_switch_test" -object "$out/autocurve_start_test" -object "$out/autocurve_link_test" -object "$out/miot_ext_test" -object "$out/service_plan_test" -object "$out/device_state_test" -object "$out/service_manager_test" -object "$out/time_sntp_test" -object "$out/miio_wire_test" -object "$out/xiaomi_policy_test" -object "$out/xiaomi_http_test" -object "$out/ota_identity_test" -object "$out/matter_ota_test" -object "$out/purifier_automation_test" -object "$out/storage_map_test" -object "$out/boot_health_test" -object "$out/onboarding_payload_test" -object "$out/factory_entropy_test" -object "$out/factory_record_test" -object "$out/stm32_update_store_test" -object "$out/stm32_update_sender_test" -object "$out/stm32_update_fetch_test" -object "$out/mcu_auto_test" -object "$out/stm32_update_link_test" -object "$out/stock_records_test" -object "$out/update_progress_test" \
    -instr-profile="$out/miot.profdata" "${sources[@]}" | tee "$out/coverage.txt"
  "$cov" export "$out/miot_uart_parser_test" "${wire[@]}" -object "$out/miot_map_3h_test" -object "$out/matter_bridge_test" -object "$out/purifier_model_test" -object "$out/miot_lifecycle_test" -object "$out/admin_arm_test" -object "$out/autocurve_state_test" -object "$out/autocurve_store_test" -object "$out/autocurve_matter_test" -object "$out/autocurve_safe_test" -object "$out/autocurve_sync_test" -object "$out/autocurve_switch_test" -object "$out/autocurve_start_test" -object "$out/autocurve_link_test" -object "$out/miot_ext_test" -object "$out/service_plan_test" -object "$out/device_state_test" -object "$out/service_manager_test" -object "$out/time_sntp_test" -object "$out/miio_wire_test" -object "$out/xiaomi_policy_test" -object "$out/xiaomi_http_test" -object "$out/ota_identity_test" -object "$out/matter_ota_test" -object "$out/purifier_automation_test" -object "$out/storage_map_test" -object "$out/boot_health_test" -object "$out/onboarding_payload_test" -object "$out/factory_entropy_test" -object "$out/factory_record_test" -object "$out/stm32_update_store_test" -object "$out/stm32_update_sender_test" -object "$out/stm32_update_fetch_test" -object "$out/mcu_auto_test" -object "$out/stm32_update_link_test" -object "$out/stock_records_test" -object "$out/update_progress_test" \
    -instr-profile="$out/miot.profdata" "${sources[@]}" > "$out/coverage.json"
  # Dispatcher fixture uses fake platform/UART dependencies. Report its full source
  # coverage separately from the pure protocol/model modules.
  "$cov" report "$out/miio_rpc_test" -instr-profile="$out/miot.profdata" "$PWD/main/xiaomi_rpc.cpp" > "$out/rpc-coverage.txt"
  "$cov" export "$out/miio_rpc_test" -instr-profile="$out/miot.profdata" "$PWD/main/xiaomi_rpc.cpp" > "$out/rpc-coverage.json"
  python3 - "$out/coverage.json" <<'PY'
import json, sys
files = json.load(open(sys.argv[1]))['data'][0]['files']
for file in files:
    percent = file['summary']['lines']['percent']
    if percent < 80:
        raise SystemExit(f"Coverage below required 80%: {file['filename']}: {percent:.2f}%")
PY
fi
