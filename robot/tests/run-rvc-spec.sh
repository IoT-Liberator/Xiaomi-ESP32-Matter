#!/usr/bin/env bash
# Portable host tests. No network, Matter runtime, MCU or serial port required.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../.." && pwd)"
out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -g -DMIOT_HOST_TEST \
  -DMIOT_PRODUCT_MJSTG1=1 \
  -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
  -I"$root/main" -I"$root/robot/main" \
  "$here/test_rvc_spec.c" "$root/robot/main/rvc_spec.c" "$root/main/miot_protocol.c" \
  -lm -o "$out/rvc_spec"
"$out/rvc_spec"
