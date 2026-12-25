#!/usr/bin/env bash
set -euo pipefail
repo=$(cd "$(dirname "$0")/.." && pwd)
: "${IDF_PATH:?Export the pinned ESP-IDF environment first}"
: "${ESP_MATTER_PATH:?Export the pinned ESP-Matter environment first}"
python3 "$repo/tools/apply-sdk-patches.py"
python3 "$repo/tools/check-sdk.py"
profile=${PURIFIER_PROFILE:-}
if [[ -z "$profile" ]]; then
  case "${MCU_MODEL:-zhimi.airpurifier.mb3}" in
    zhimi.airp.meb1|zhimi.airp.mb5|zhimi.airp.vb4|zhimi.airpurifier.za1) profile=${MCU_MODEL##*.} ;;
    *) profile=mb3 ;;
  esac
fi
variant=${PURIFIER_VARIANT:-sim}
case "$variant" in
  sim) suffix=sim ;;
  candidate) suffix=matter ;;
  *) echo "Unknown PURIFIER_VARIANT: $variant" >&2; exit 2 ;;
esac
case "$profile" in
  mb3) model=zhimi.airpurifier.mb3; project=airpurifier_3h_matter ;;
  meb1|mb5|vb4) model=zhimi.airp.$profile; project=airpurifier_${profile}_${suffix} ;;
  za1) model=zhimi.airpurifier.za1; project=airpurifier_za1_${suffix} ;;
  all) model=zhimi.airpurifier.mb3; project=airpurifier_matter ;; # the superset of the options
  *) echo "Unknown PURIFIER_PROFILE: $profile" >&2; exit 2 ;;
esac
if [[ -n ${MCU_MODEL:-} && $MCU_MODEL != "$model" ]]; then
  echo "MCU_MODEL and PURIFIER_PROFILE must select the same supported purifier" >&2
  exit 2
fi
out=${MATTER_BUILD_OUT:-$repo/build-matter}
if [[ $profile != mb3 ]]; then
  root="$repo/build-$profile"
  if [[ $variant == candidate ]]; then root="$root-candidate"; fi
  out=${MATTER_BUILD_OUT:-$root}
fi
key=${OTA_SIGNING_KEY:-$repo/ota-signing-key.pem}
key=$(python3 -c 'from pathlib import Path; import sys; print(Path(sys.argv[1]).resolve())' "$key")
[[ -f "$key" ]] || { echo "Missing OTA_SIGNING_KEY; generate a private ECDSA key with espsecure.py generate_signing_key --version 1." >&2; exit 1; }
# CHIP/IDF linker and GN scripts split whitespace in paths. Build an owned source mirror.
stage=${MATTER_BUILD_STAGE:-${TMPDIR:-/tmp}/airpurifier-3h-matter-build-${UID}}
[[ "$stage" != *' '* && "$stage" != / && "$stage" != "$repo" ]] || exit 2
if [[ -d "$stage" && ! -f "$stage/.3h-build-stage" ]]; then
  echo "Refusing to reuse an unmarked build stage: $stage" >&2; exit 2
fi
mkdir -p "$stage"
touch "$stage/.3h-build-stage"
# Compare content, and timestamp changed mirror files at transfer time. Preserving
# an edit timestamp older than an object built from the previous mirror can make
# Ninja reuse stale code after a source-changed-during-build rejection.
rsync -a --checksum --no-times --omit-dir-times --delete --exclude='.3h-build-stage' --exclude='.3h-sdk-pair' --exclude='.git' --exclude='/.mcu' --exclude='build*' \
  --exclude='managed_components' --exclude='sdkconfig' --exclude='sdkconfig.*.old' \
  --exclude='sdkconfig.matter*' --exclude='provisioning' --exclude='*.pem' \
  "$repo/" "$stage/"
ln -sf "$key" "$stage/ota-signing-key.pem"
# The public key of the MCU firmware's signatures, for the image with the MIIO extensions
# (docs/MCU_UPDATE.md, "Who made the image"). Public: no secret goes into the build.
mcu_key=${MCU_SIGNING_PUBKEY:-$repo/mcu-signing-key.pub.pem}
rm -f "$stage/mcu-signing-key.pub.pem"
if [[ -f "$mcu_key" ]]; then
  ln -sf "$(python3 -c 'from pathlib import Path; import sys; print(Path(sys.argv[1]).resolve())' "$mcu_key")" \
    "$stage/mcu-signing-key.pub.pem"
fi
cd "$stage"
# A stage built with another SDK pair or toolchain keeps CMake's cached compiler and the
# downloaded components of that pair: start it over when the pair changes.
sdk_pair="$(cat "$repo/sdk-versions.json") ${IDF_PATH:-} $(command -v xtensa-esp32-elf-gcc || true)"
if [[ ! -f .3h-sdk-pair || "$(cat .3h-sdk-pair)" != "$sdk_pair" ]]; then
  rm -rf build managed_components
  printf '%s' "$sdk_pair" > .3h-sdk-pair
fi
# Both public keys are generated into the build and follow the file times of the keys only: another key with an
# older file would leave the one from before in the image. They are made anew for every build.
rm -f build/signature_verification_key.bin build/bootloader/esp-idf/bootloader_support/signature_verification_key.bin \
  build/esp-idf/main/stm32_update_key.c
cp sdkconfig.defaults sdkconfig
# Every profile has the MCU updater, the common UART and service 91.
python3 "$repo/tools/product_catalog.py" kconfig "$model" >> sdkconfig
if [[ $profile != mb3 ]]; then
  # Complete BLE names and DNS-SD DN are model-specific in matter_runtime.cpp.
  printf 'CONFIG_BLE_DEVICE_NAME_PREFIX="Mi AP-"\n' >> sdkconfig
  # The original partition table of a 4 Pro has no MD5 entry. With the check on, ESP-IDF
  # refuses the whole table and the application finds neither NVS nor its OTA slots.
  printf '# CONFIG_PARTITION_TABLE_MD5 is not set\n' >> sdkconfig
fi
# SDKCONFIG_EXTRA names a Kconfig fragment appended last: for A/B measurements or the 3H simulator
# (docs/SIZE_BUDGET.md). An image built with it is not a deliverable of this repository.
if [[ -n "${SDKCONFIG_EXTRA:-}" ]]; then
  cat "$SDKCONFIG_EXTRA" >> sdkconfig
fi
read -r source_version source_number < <(python3 "$repo/tools/release-version.py" --defaults)
# Caller version overrides are allowed. The selected model owns the project and output names.
idf.py -B build -DPROJECT_VER="$source_version" -DPROJECT_VER_NUMBER="$source_number" "$@" -DPURIFIER_PROFILE="$profile" -DPURIFIER_VARIANT="$variant" build
python3 "$repo/tools/check-sdk.py"
image_keys=(ota-signing-key.pem)
if grep -qx 'CONFIG_MCU_MIIO_EXT=y' sdkconfig; then
  image_keys+=(mcu-signing-key.pub.pem)
fi
python3 "$repo/tools/check-image-keys.py" "build/$project.bin" "${image_keys[@]}"
mkdir -p "$out"
# Size and build-flag evidence for tools/verify-firmware.py and docs/SIZE_BUDGET.md.
# The tool prints its tables on one stream and the image total on the other: keep both.
idf.py -B build size > "$out/size.txt" 2>&1
idf.py -B build size-components > "$out/size-components.txt" 2>&1
python3 "$repo/tools/build-evidence.py" build "$out"
# Export only public deliverables; the signing key is never copied.
cp "build/$project.bin" "build/$project.elf" "build/$project.map" "build/$project-ota.bin" build/ota_data_initial.bin "$out/"
[[ ! -f build/sdkconfig.json ]] || cp build/sdkconfig.json "$out/"
cp -R build/bootloader build/partition_table "$out/"
# The MCU key the image trusts, public, so that a bench knows which key its MCU images need.
rm -f "$out/mcu-signing-key.pub.pem"
if grep -qx 'CONFIG_MCU_MIIO_EXT=y' sdkconfig; then
  cp -L mcu-signing-key.pub.pem "$out/mcu-signing-key.pub.pem"
fi
cp sdkconfig "$out/sdkconfig.validated"
cp dependencies.lock "$repo/dependencies.lock"

# Prove that delivered binaries were built from this exact source/configuration set.
python3 - "$repo" "$stage" "$out" <<'PY_MANIFEST'
from pathlib import Path
import hashlib, json, sys
repo, stage, out = map(Path, sys.argv[1:])
paths = [p for d in ('main', 'components', 'products/zhimi.airpurifier.mb3') for p in (repo / d).rglob('*')
         if p.is_file() and p.suffix in ('.c', '.cpp', '.h', '.txt', '.yml', '.cmake')]
paths += [repo / p for p in ('CMakeLists.txt', 'sdkconfig.defaults', 'partitions-stock.csv', 'sdk-versions.json', 'sdk-patches.json', 'dependencies.lock', 'tools/sdk-patches/wifi-broker.patch',
                            'tools/sdk-patches/unused-clusters.patch', 'tools/sdk-patches/start-result.patch')]
manifest = {}
for path in sorted(set(paths)):
    relative = path.relative_to(repo).as_posix()
    if path.read_bytes() != (stage / relative).read_bytes():
        raise SystemExit('Source changed during build: ' + relative)
    manifest[relative] = hashlib.sha256(path.read_bytes()).hexdigest()
(out / 'source-sha256.json').write_text(json.dumps(manifest, indent=2) + '\n')
PY_MANIFEST
