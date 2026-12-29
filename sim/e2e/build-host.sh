#!/usr/bin/env bash
# Builds the ESP32's side of the end-to-end update simulation from the firmware's own sources
# (sim/e2e/update_host.c names them). Output: build/e2e/update-host.
set -euo pipefail
cd "$(dirname "$0")/../.."
out=build/e2e
mkdir -p "$out"
crypto_flags=($(pkg-config --cflags --libs openssl))
# Warnings are not errors here: tools/run-host-tests.sh holds the firmware's sources to that, with
# the compiler CI uses for them.
"${CC:-cc}" -DMIOT_HOST_TEST -DMIOT_EXT_HOST_TEST -std=c11 -Wall -Wextra -g -O1 \
  -fsanitize=address,undefined -fno-omit-frame-pointer \
  -I. -Imain -Itests \
  -o "$out/update-host" \
  sim/e2e/update_host.c \
  tests/support/stm32_update/flash_model.c \
  main/stm32_update_store.c main/stm32_update_link.c main/stm32_update_sender.c \
  main/miot_ext.c main/air_session.c main/air_wire.c main/air_sources.c main/miot_map_3h.c main/miot_uart.c main/miot_protocol.c main/miot_lifecycle.c \
  "${crypto_flags[@]}" -lm
echo "$out/update-host"
