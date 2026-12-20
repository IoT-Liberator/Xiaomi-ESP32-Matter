#!/usr/bin/env bash
# The caller has built and verified the 3H and MJSTG1 applications with this key.
set -euo pipefail
cd "$(dirname "$0")/.."
: "${OTA_SIGNING_KEY:?Set OTA_SIGNING_KEY to the ESP32 signing identity}"
: "${MATTER_BUILD_STAGE:?Use the same stage as the 3H build}"
companion=${1:?Pass the unsigned Matter companion from the pinned XDUMPER build}
python3 tools/xiaomi_ota.py build-matter/airpurifier_3h_matter.bin
python3 tools/xiaomi_ota.py build-rvc-release/robot_rvc_matter.bin
python3 tools/package-xdumper.py "$companion"
for profile in meb1 mb5 vb4 za1; do
  out="$PWD/build-candidates/$profile"
  PURIFIER_PROFILE="$profile" PURIFIER_VARIANT=candidate MATTER_BUILD_OUT="$out" ./tools/build-firmware.sh
  python3 tools/verify-purifier-candidate.py --key "$OTA_SIGNING_KEY" --profile "$profile" --build "$out"
  cp "$out/verification.json" "$out/$profile-verification.json"
done
