#!/usr/bin/env bash
# Host-only MJSTG1 onboarding model and loopback UDP transport with a synthetic provider.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../.." && pwd)"
out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT
common=(-std=c++17 -Wall -Wextra -Werror -g -DMIOT_HOST_TEST -DMIOT_PRODUCT_MJSTG1=1
        "-fsanitize=address,undefined" -fno-sanitize-recover=all -fno-omit-frame-pointer
        -I"$root/main" -I"$root/tests/support" "$root/main/wifi_broker.cpp")
"${CXX:-c++}" "${common[@]}" "$here/test_softap_broker.cpp" -o "$out/softap"
"$out/softap"
"${CXX:-c++}" "${common[@]}" -pthread -I"$here/softap_support" -I"$root/robot/main" \
  -DCONFIG_ESP_WIFI_SOFTAP_SUPPORT=1 -DCONFIG_LWIP_DHCPS=1 \
  "$here/test_softap_udp.cpp" "$root/robot/main/rvc_softap_radio.cpp" \
  "$root/robot/main/rvc_softap_udp.cpp" -o "$out/udp"
"$out/udp"

# Same wire codec and JSON envelope as the 3H, with a synthetic setup session.
# shellcheck disable=SC2207
cjson=($(pkg-config --cflags --libs libcjson))
# shellcheck disable=SC2207
crypto=($(pkg-config --cflags openssl))
for source in miio_wire xiaomi_policy; do
    "${CC:-cc}" -std=c11 -Wall -Wextra -Werror -g -DMIOT_HOST_TEST \
        -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
        "${crypto[@]}" -c "$root/main/$source.c" -o "$out/$source.o"
done
# shellcheck disable=SC2046
"${CXX:-c++}" "${common[@]}" -I"$here/softap_support" -I"$root/robot/main" \
    -DCONFIG_ESP_WIFI_SOFTAP_SUPPORT=1 -DCONFIG_LWIP_DHCPS=1 \
    "$here/test_softap_miio.cpp" "$root/robot/main/rvc_softap_miio.cpp" \
    "$out/miio_wire.o" "$out/xiaomi_policy.o" "${cjson[@]}" $(pkg-config --libs openssl) -o "$out/miio"
"$out/miio"

# Local-owner policy and lease checks use a synthetic SDK and in-memory packets only.
# shellcheck disable=SC2046
"${CXX:-c++}" "${common[@]}" -pthread -I"$here/softap_support" -I"$root/robot/main" \
    -DCONFIG_ESP_WIFI_SOFTAP_SUPPORT=1 -DCONFIG_LWIP_DHCPS=1 -DRVC_SOFTAP=1 -DRVC_SOFTAP_OWNER=1 \
    "$here/test_softap_owner.cpp" "$root/robot/main/rvc_softap_owner.cpp" \
    "$root/robot/main/rvc_softap_miio.cpp" "$root/main/xiaomi_enrollment.cpp" \
    "$out/miio_wire.o" "$out/xiaomi_policy.o" "${cjson[@]}" $(pkg-config --libs openssl) -o "$out/owner"
"$out/owner"
