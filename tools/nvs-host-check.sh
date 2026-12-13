#!/usr/bin/env bash
# Validate tools/nvs_sizing.py against the NVS implementation of the pinned ESP-IDF, on the host.
# Usage: tools/nvs-host-check.sh /path/to/esp-idf
# Only the library's page, page manager and storage sources are compiled, over a partition held
# in memory (tools/nvs-host-check/); no ESP-IDF tools and no target are involved.
set -euo pipefail
cd "$(dirname "$0")/.."
idf=${1:-${IDF_PATH:-}}
nvs=$idf/components/nvs_flash
[[ -n "$idf" && -f "$nvs/src/nvs_storage.cpp" ]] || { echo "Usage: $0 /path/to/esp-idf" >&2; exit 2; }
out=build/host-tests/nvs-host-check
mkdir -p "$out"
coverage=0
source tools/host-compilers.sh
# The page as the firmware compiles it: ESP-IDF's, with the one correction of
# tools/nvs_page_fix.cmake. Every program below but the characterization uses it.
cmake -DIN="$nvs/src/nvs_page.cpp" -DOUT="$PWD/$out/nvs_page_fixed.cpp" -P tools/nvs_page_fix.cmake
page="$out/nvs_page_fixed.cpp"
"${CXX:-c++}" -std=gnu++17 -O1 -g -Itools/nvs-host-check/stubs -I"$nvs/include" -I"$nvs/src" \
  -I"$nvs/private_include" tools/nvs-host-check/nvs_host_check.cpp "$nvs/src/nvs_storage.cpp" \
  "$page" "$nvs/src/nvs_pagemanager.cpp" "$nvs/src/nvs_item_hash_list.cpp" \
  "$nvs/src/nvs_types.cpp" -o "$out/nvs_host_check"
python3 tools/nvs_sizing.py --host-check "$out/nvs_host_check" | tee "$out/report.txt"
# A failed replacement of a blob on a full store keeps the old value in the pinned ESP-IDF (ESP-IDF
# 5.5 lost it), and succeeds when there is room (docs/STORAGE_MAP.md).
"${CXX:-c++}" -std=gnu++17 -O1 -g -Itools/nvs-host-check/stubs -I"$nvs/include" -I"$nvs/src" \
  -I"$nvs/private_include" tools/nvs-host-check/nvs_replace_failure.cpp "$nvs/src/nvs_storage.cpp" \
  "$page" "$nvs/src/nvs_pagemanager.cpp" "$nvs/src/nvs_item_hash_list.cpp" \
  "$nvs/src/nvs_types.cpp" -o "$out/nvs_replace_failure"
"$out/nvs_replace_failure" | tee -a "$out/report.txt"
# The gate that keeps Matter's storage from filling up, with the firmware's own sources, over the
# same implementation: refusal, the reserve, power loss, removal (docs/STORAGE_MAP.md).
for source in matter_store_rule matter_storage_guard matter_store_gate; do
  "${CC:-cc}" -std=gnu11 -O1 -g -Wall -Wextra -Werror -DMATTER_STORE_GATE_HOST -Imain \
    -Itools/nvs-host-check/stubs -I"$nvs/include" -c "main/$source.c" -o "$out/$source.o"
done
"${CXX:-c++}" -std=gnu++17 -O1 -g -DMATTER_STORE_GATE_HOST -Imain -Itools/nvs-host-check/stubs -I"$nvs/include" \
  -I"$nvs/src" -I"$nvs/private_include" tools/nvs-host-check/nvs_store_gate.cpp "$out/matter_store_rule.o" \
  "$out/matter_storage_guard.o" "$out/matter_store_gate.o" "$nvs/src/nvs_storage.cpp" "$page" \
  "$nvs/src/nvs_pagemanager.cpp" "$nvs/src/nvs_item_hash_list.cpp" "$nvs/src/nvs_types.cpp" -o "$out/nvs_store_gate"
"$out/nvs_store_gate" | tee "$out/store-gate.json"
# Apart from it, the characterization of ESP-IDF's own page: the defect the correction closes.
"${CXX:-c++}" -std=gnu++17 -O1 -g -DMATTER_STORE_GATE_HOST -DNVS_PAGE_AS_PINNED -Imain -Itools/nvs-host-check/stubs \
  -I"$nvs/include" -I"$nvs/src" -I"$nvs/private_include" tools/nvs-host-check/nvs_store_gate.cpp \
  "$out/matter_store_rule.o" "$out/matter_storage_guard.o" "$out/matter_store_gate.o" "$nvs/src/nvs_storage.cpp" \
  "$nvs/src/nvs_page.cpp" "$nvs/src/nvs_pagemanager.cpp" "$nvs/src/nvs_item_hash_list.cpp" "$nvs/src/nvs_types.cpp" \
  -o "$out/nvs_page_pinned"
"$out/nvs_page_pinned" | tee "$out/page-pinned.json"
NVS_HOST_CHECK="$PWD/$out/nvs_host_check" NVS_STORE_GATE="$PWD/$out/store-gate.json" \
  NVS_PAGE_PINNED="$PWD/$out/page-pinned.json" python3 -m unittest discover -s tests -p "nvs_sizing_test.py"
# The enrollment image of tools/dev-enrollment.py, opened by the same implementation.
"${CXX:-c++}" -std=gnu++17 -O1 -g -Itools/nvs-host-check/stubs -I"$nvs/include" -I"$nvs/src" \
  -I"$nvs/private_include" tools/nvs-host-check/nvs_image_read.cpp "$nvs/src/nvs_storage.cpp" \
  "$page" "$nvs/src/nvs_pagemanager.cpp" "$nvs/src/nvs_item_hash_list.cpp" \
  "$nvs/src/nvs_types.cpp" -o "$out/nvs_image_read"
NVS_IMAGE_READ="$PWD/$out/nvs_image_read" python3 -m unittest discover -s tests -p "dev_enrollment_test.py"
