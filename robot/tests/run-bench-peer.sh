#!/usr/bin/env bash
# Synthetic peer and product protocol in one process. No UART, radio or sockets.
set -euo pipefail
cd "$(dirname "$0")/../.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -g -DMIOT_HOST_TEST -DMIOT_PRODUCT_MJSTG1=1 \
  -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
  -Imain -Irobot/main -Isim/rvc sim/rvc/bench_peer.c robot/tests/test_bench_peer.c \
  main/miot_protocol.c robot/main/rvc_model.c robot/main/rvc_spec.c -lm -o "$out/bench-peer"
"$out/bench-peer"
