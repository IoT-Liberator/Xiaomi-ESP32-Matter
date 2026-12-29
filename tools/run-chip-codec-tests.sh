#!/usr/bin/env bash
# The normal host suite uses OpenSSL before SDK checkout. Repeat against CHIP.
set -euo pipefail
cd "$(dirname "$0")/.."
sdk=${1:?pass the connectedhomeip root}
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
cxx=("${CXX:-c++}" -std=c++17 -Imain -I"$sdk/src" main/base64_text.cpp "$sdk/src/lib/support/Base64.cpp")
openssl=($(pkg-config --cflags --libs openssl))
"${cxx[@]}" tests/base64_text_test.cpp "${openssl[@]}" -o "$out/codec"
"$out/codec"
