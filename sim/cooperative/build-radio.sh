#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror -fPIC -shared -Imain \
    -DMIOT_HOST_TEST -DMIOT_EXT_HOST_TEST -DPURIFIER_UNIFIED=1 \
    sim/cooperative/radio.c main/air_{session,wire,sources}.c \
    main/miot_{ext,map_3h,uart,protocol,lifecycle}.c main/mcu_link_miio.c \
    main/purifier_{model,profile}.c -lm -o "$1/air.so"
