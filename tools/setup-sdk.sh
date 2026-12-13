#!/usr/bin/env bash
set -euo pipefail
repo=$(cd "$(dirname "$0")/.." && pwd)
root=${1:?Usage: tools/setup-sdk.sh /path/without/spaces}
[[ "$root" != *' '* ]] || { echo "Use a path without spaces" >&2; exit 2; }
# CHIP pins mobly==1.13, which requires Python >=3.11. CI pins 3.11.15; any newer
# interpreter is accepted for local setups, with a warning that its venvs will differ from CI.
python3 - <<'PY'
import sys
found = sys.version.split()[0]
if sys.version_info[:2] < (3, 11):
    raise SystemExit('SDK setup requires Python >= 3.11 on PATH (CI uses 3.11.15); '
                     f'found {found}')
if sys.version_info[:2] != (3, 11):
    print(f'warning: Python {found} on PATH; CI bootstraps with 3.11.15, so the SDK '
          'virtual environments will not be byte-identical to CI. Prefer python3.11 '
          'on PATH to reproduce CI exactly.', file=sys.stderr)
PY
mkdir -p "$root"
# Pigweed/GN labels must agree with the physical path (e.g. macOS /tmp -> /private/tmp).
root=$(cd "$root" && pwd -P)
revision() { python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))[sys.argv[2]]["commit"])' "$repo/sdk-versions.json" "$1"; }
checkout() {
  local url=$1 target=$2 sha=$3
  if [[ ! -d "$target" ]]; then
    git init "$target"
    git -C "$target" remote add origin "$url"
    git -C "$target" fetch --depth 1 origin "$sha"
    git -C "$target" checkout --detach FETCH_HEAD
  fi
  [[ $(git -C "$target" rev-parse HEAD) == "$sha" ]] || { echo "Unexpected checkout: $target" >&2; exit 2; }
}
checkout https://github.com/espressif/esp-idf.git "$root/esp-idf" "$(revision esp_idf)"
git -C "$root/esp-idf" submodule update --init --recursive --depth 1 --jobs 8
"$root/esp-idf/install.sh" esp32
. "$root/esp-idf/export.sh"
checkout https://github.com/espressif/esp-matter.git "$root/esp-matter" "$(revision esp_matter)"
git -C "$root/esp-matter" submodule update --init --depth 1
cd "$root/esp-matter/connectedhomeip/connectedhomeip"
python3 scripts/checkout_submodules.py --platform esp32 --shallow
cd "$root/esp-matter"
./install.sh --no-host-tool
export ESP_MATTER_PATH="$root/esp-matter"
. ./export.sh
python3 "$repo/tools/apply-sdk-patches.py"
python3 "$repo/tools/check-sdk.py"
printf 'SDK ready. Source %s/esp-idf/export.sh and %s/esp-matter/export.sh\n' "$root" "$root"
