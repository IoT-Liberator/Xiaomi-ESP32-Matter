#!/usr/bin/env bash
# Exercise the companion's four emulated MIIO dialects with independent line fixtures.
set -euo pipefail
cd "$(dirname "$0")/.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
flags=(-std=c11 -Wall -Wextra -Werror -g -Imain -DMIOT_HOST_TEST -DMIOT_EXT_HOST_TEST)
if [[ ${1:-} == --sanitize ]]; then
  flags+=(-fsanitize=address,undefined -fno-omit-frame-pointer)
fi
for profile in MEB1 MB5 VB4 ZA1; do
  limit=1000
  if [[ $profile == ZA1 ]]; then limit=600; fi
  # The image for one model, then the image for all five told that it runs on this one.
  for image in "-DPURIFIER_$profile=1 -DPURIFIER_PM_MAX=$limit" -DPURIFIER_UNIFIED=1; do
  read -ra defines <<<"$image"
  "${CC:-cc}" "${flags[@]}" "${defines[@]}" "-DTEST_ID=PURIFIER_ID_$profile" -o "$out/$profile" \
    tests/purifier_wire_test.c main/miot_ext.c main/mcu_link_miio.c main/miot_map_3h.c \
    main/miot_uart.c main/miot_protocol.c main/miot_lifecycle.c main/purifier_model.c main/purifier_profile.c -lm
  "$out/$profile"
  done
done
