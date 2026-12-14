#!/usr/bin/env bash
# Build the physical MJSTG1 FULL profile in its own IDF tree. Only export
# the signed application, its Matter envelope and their verification report.
set -euo pipefail
umask 077
repo=$(cd "$(dirname "$0")/.." && pwd)
tag=${1:?Usage: build-rvc-release.sh vMAJOR.MINOR.PATCH}
: "${IDF_PATH:?Export the pinned ESP-IDF environment first}"
: "${ESP_MATTER_PATH:?Export the pinned ESP-Matter environment first}"
: "${OTA_SIGNING_KEY:?Set OTA_SIGNING_KEY to the retained signing key path}"
key=$(python3 -c 'from pathlib import Path; import sys; print(Path(sys.argv[1]).resolve(strict=True))' "$OTA_SIGNING_KEY")
python3 -B "$repo/tools/release-version.py" "$tag"
python3 -B "$repo/tools/check-sdk.py"
out=${RVC_BUILD_OUT:-$repo/build-rvc-release}
mkdir -p "$out"
out=$(cd "$out" && pwd)

# A local offline build can prepopulate robot/managed_components in a
# fresh stage. Do not reuse simulator CMake caches or staged SDK configs.
stage=${RVC_BUILD_STAGE:-$(mktemp -d "${TMPDIR:-/tmp}/rvc-release.XXXXXXXX")}
mkdir -p "$stage"
stage=$(cd "$stage" && pwd)
if [[ "$stage" == "$repo" || -e "$stage/robot/build-full" || -e "$stage/robot/sdkconfig.full" ]]; then
  echo 'Use a fresh RVC_BUILD_STAGE' >&2
  exit 2
fi
cleanup() {
  if [[ -z "${RVC_BUILD_STAGE:-}" ]]; then
    rm -rf -- "$stage"
  elif [[ -L "$stage/robot/ota-signing-key.pem" ]]; then
    rm -- "$stage/robot/ota-signing-key.pem"
  fi
}
mkdir -p "$stage/tools" "$stage/robot"
ln -s "$key" "$stage/robot/ota-signing-key.pem"
trap cleanup EXIT
rsync -a --exclude='build*' --exclude='managed_components' --exclude='*.pem' \
  --exclude='sdkconfig' --exclude='sdkconfig.*.old' --exclude='sdkconfig.full' --exclude='provisioning' \
  "$repo/robot" "$repo/main" "$repo/products" "$repo/components" "$stage/"
cp "$repo"/tools/{nvs_page_fix.cmake,release-version.py,release_policy.py} "$stage/tools/"
cp "$repo"/{CMakeLists.txt,partitions-stock.csv,sdk-versions.json} "$stage/"
cp "$repo/dependencies.lock" "$stage/robot/dependencies.lock"
if [[ -n "${RVC_MANAGED_COMPONENTS:-}" ]]; then
  rsync -a "$RVC_MANAGED_COMPONENTS/" "$stage/robot/managed_components/"
fi
export IDF_TARGET=esp32 IDF_COMPONENT_CHECK_NEW_VERSION=0
cd "$stage/robot"
idf.py -B build-full \
  -DRVC_XIAOMI_CLOUD=ON -DRVC_MIOT_CONTROL=ON -DRVC_SOFTAP_OWNER=ON \
  -DRVC_BENCH_AMICRO=OFF -DRVC_BENCH_J1=OFF -DRVC_SOFTAP_LAB=OFF \
  -DRVC_UART_DIAGNOSTICS=ON -DSDKCONFIG="$PWD/sdkconfig.full" \
  '-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.cloud;sdkconfig.ota;sdkconfig.softap-owner' build
python3 -B tests/check_release_version.py build-full
python3 -B "$repo/tools/verify-rvc-release.py" --build build-full --tag "$tag" --key "$key"
cp build-full/{robot_rvc_matter.bin,robot_rvc_matter-ota.bin,robot-verification.json} "$out/"
