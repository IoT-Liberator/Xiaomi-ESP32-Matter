#!/usr/bin/env bash
# The caller has built and verified the purifier and MJSTG1 applications with this key.
set -euo pipefail
cd "$(dirname "$0")/.."
: "${OTA_SIGNING_KEY:?Set OTA_SIGNING_KEY to the ESP32 signing identity}"
companion=${1:?Pass the unsigned Matter companion from the pinned XDUMPER build}
python3 tools/xiaomi_ota.py build-rvc-release/robot_rvc_matter.bin
python3 tools/package-xdumper.py "$companion"
# The way from an installed image for one model to the one for all (docs/UNIFIED_IMAGE.md): the models that have run
# this firmware on real hardware.
mkdir -p build-matter/from-one-model
for model in 3h vb4; do
  python3 tools/rename-image.py build-matter/airpurifier_matter-ota.bin "airpurifier_${model}_matter" \
    "$OTA_SIGNING_KEY" "build-matter/from-one-model/airpurifier_${model}_matter-ota.bin"
done
