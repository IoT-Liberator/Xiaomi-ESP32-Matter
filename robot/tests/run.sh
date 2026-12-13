#!/usr/bin/env bash
# Host tests of the robot build: the MIoT <-> RVC translation, with sanitizers.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT
cc="${CC:-cc}"
"$cc" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -fno-omit-frame-pointer \
  -I"$here/../main" "$here/../main/rvc_model.c" "$here/test_rvc_model.c" -o "$out/test_rvc_model"
"$out/test_rvc_model"
timeout_s="$(awk -F= '/^CONFIG_ESP_TASK_WDT_TIMEOUT_S=/{print $2}' "$here/../sdkconfig.defaults")"
"$cc" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -fno-omit-frame-pointer \
  -DMIOT_HOST_TEST -DCONFIG_ESP_TASK_WDT_TIMEOUT_S="$timeout_s" -I"$here/../main" \
  "$here/test_rvc_watchdog.c" -o "$out/test_rvc_watchdog"
"$out/test_rvc_watchdog"
bash "$here/run-softap.sh"
python3 -B "$here/test_station.py"
python3 -B "$here/test_admission.py"
bash "$here/run-rvc-spec.sh"
root="$(cd "$here/../.." && pwd)"
"$cc" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -fno-omit-frame-pointer \
  -DMIOT_HOST_TEST -DMIOT_PRODUCT_MJSTG1=1 -I"$here/console" -I"$root/main" -I"$here/../main" \
  "$here/test_rvc_console.c" "$here/../main/rvc_model.c" "$here/../main/rvc_spec.c" \
  "$root/main/miot_protocol.c" "$root/main/miot_lifecycle.c" "$root/main/miot_uart.c" \
  -lm -o "$out/test_rvc_console"
"$out/test_rvc_console"
