# Size and memory budget

All six ESP32 OTA applications target the [4 MiB reference layout](../partitions-stock.csv).
The unit keeps its two application slots. Compare the **signed application**
with one slot. The Matter header and the Xiaomi CRC belong to the transport
package and do not consume application space.

## The budget

| Resource | Value | How to interpret it |
| --- | ---: | --- |
| `miio_fw1` at `0x10000` | 1,441,792 bytes | First `0x160000`-byte application slot |
| `miio_fw2` at `0x170000` | 1,441,792 bytes | Second slot of the same size |
| Largest signed application | 1,441,780 bytes | Largest padded image that fits either slot |
| ESP-IDF v1 signature block | 68 bytes | Included in the signed file size |
| Signed size increment | 65,536 bytes | The file ends 12 bytes before a 64 KiB boundary |

**Twelve free bytes can still leave room for code.** At the largest signed
size, the last 12 bytes of the slot cannot hold another padding increment.
A change that fits inside the existing padding can leave the file size
unchanged. Compare the raw sizes and verify the resulting signed file after
rebuilding. The [size accounting](../tools/size_budget.py) distinguishes
these measurements.

| Field in a purifier's `verification.json` | Meaning |
| --- | --- |
| `signed_app_bytes` | Length of the signed `.bin` installed in the slot |
| `slot_free_bytes` | Slot capacity minus signed file length |
| `stock_slot_headroom_bytes` | Largest valid padded size minus current signed file length |
| `raw_image_bytes` | Total image size from `idf.py size` before file headers, alignment, digest and signing |
| `raw_growth_before_next_step_bytes` | Current signed size minus 68 bytes and raw size |
| `raw_growth_before_slot_limit_bytes` | Largest valid signed size minus 68 bytes and raw size |
| `static_dram_bytes`, `dram_bytes` | Static data usage and available DRAM region in the linker's size report |
| `static_iram_bytes`, `iram_bytes` | Instruction RAM usage and available IRAM region in that report |

The two raw growth estimates include space that headers, alignment and the
digest will use. The signed file is the final test of fit. MJSTG1 FULL
reports `signed_app_bytes`, `ota_slot_bytes` and `slot_free_bytes` in
`robot-verification.json`. Its release helper exports a smaller report
than the purifier helper.

## Static data and text codecs

For the current image see the [0.9.4 measurements](COOPERATIVE_RESOURCES.md#operating-profiles-on-094).
In the [initial 9003 comparison](COOPERATIVE_RESOURCES.md#measured-images), flash code grew
from 1,230,506 to 1,235,122 bytes. The read-only data section decreased
from 106,336 to 99,760 bytes. These two changes account for the 1,960-byte
net decrease. The [TLS settings](../sdkconfig.defaults) use fewer software
AES tables, omit runtime PEM parsing and retain the same trust anchor.
Periodic [MIIO reads](../main/miot_map_3h.c) store only addresses until
building the request. The 19,164 bytes of initialized DRAM are unchanged.

| Linked object | Bytes | Format |
| --- | ---: | --- |
| DAC and PAI | 493 + 449 | DER certificates |
| Certification Declaration | 235 | Signed binary declaration |
| Shared development public and private keys | 65 + 32 | Raw key material |
| Five size fields | 20 | 32-bit lengths |
| Mijia Root | 367 | [DER](../main/certs/mijia-root.der), formerly 555 bytes as a PEM string |

These symbols total 1,661 bytes, including 1,309 bytes of certificates.
The [cloud client](../main/xiaomi_cloud.cpp) parses the flash-backed DER
without a copy. The development chain is separate from the per-unit
[setup record](FACTORY_DATA.md) and each fabric's operational credentials.
The commissioner supplies its own attestation trust store. The device does
not need to embed that store for its own attestation.

The remaining Base64 uses have different compatibility requirements.

* The [Xiaomi OTS response](../main/xiaomi_ots.c) carries a 32-byte digest
  as a 44-character JSON `sign` field. Changing the encoding would change
  the peer protocol.
* The pinned CHIP `ESP32FactoryDataProvider` reads the SPAKE2+ salt and
  verifier as Base64 strings. [Factory provisioning](../main/factory_record.c)
  writes this format. CHIP also uses Base64 to look up resumable sessions,
  and ESP-Matter uses it to form attribute keys from 10 binary bytes.

[AutoCurve](AUTO_CURVE.md#the-persistent-state) uses 65-byte binary records
and no text codec. The NVS blob metadata costs one more entry per record
than the old 88-character string. The fresh [storage model](STORAGE_MAP.md)
includes both records. On previously used units two ignored strings could
occupy another eight entries.

[One adapter](../main/base64_text.cpp) reuses the linked CHIP codec.
In `xtensa-esp-elf-nm -CS --size-sort --radix=d` the seven CHIP Base64
functions total 573 bytes and the C adapter uses 22 bytes.
These are symbol sizes, not an estimate of recoverable flash. No
`mbedtls_base64_*` or `mbedtls_pem_*` symbol remains in the purifier ELF,
even though `CONFIG_MBEDTLS_BASE64_C` is enabled. Build-time signing tools
can still read PEM files on the host.

## Reproduce the measurements

Build and verify the [image](BUILDING.md) first, with the key paths from the
build guide, and check the effective configuration.

```sh
python3 -B tools/verify-firmware.py --build build-matter --key "$OTA_SIGNING_KEY"
python3 -B tools/product_catalog.py kconfig zhimi.airpurifier.mb3 > build-matter/purifier.kconfig
python3 -B tools/check-sdkconfig.py build-matter/sdkconfig.validated \
  sdkconfig.defaults build-matter/purifier.kconfig
python3 -B tools/check-mcu-link-symbols.py zhimi.airpurifier.mb3 \
  build-matter/airpurifier_matter.map
```

Read the files under the selected output directory.

* `size.txt` and `size-components.txt` show the total and per-archive
  costs. The linker map identifies the objects and symbols that survived
  section removal.
* [build-evidence.py](../tools/build-evidence.py) records the connectedhomeip
  compiler flags in `chip-build-flags.txt`. Check the Ninja rule's argument
  order. The last optimization flag wins when both `-Og` and `-Os` appear.
* `stack-usage.txt` lists the compiler's stack estimate for each application
  function. Nested calls, task stacks and interrupt handling require a
  separate runtime measurement.
* `sdkconfig.validated` records the effective options. Later configuration
  fragments override earlier ones. [check-sdkconfig.py](../tools/check-sdkconfig.py)
  compares the requested fragments in order and identifies missing or
  overridden settings.

The [build workflow](../.github/workflows/build.yml) publishes these reports
in `size-evidence`. Its optional `ab_kconfig` input compares a second 3H
build against the standard one. Locally, set `SDKCONFIG_EXTRA` to the
absolute path of the experimental fragment and `MATTER_BUILD_OUT` to a
separate output directory. Compare one profile and SDK revision at a time.
The [3H emulator image](../tools/e2e-test-image.kconfig) uses verbose
logging and a single large application slot. That layout has no second
slot for an ESP32 OTA trial or rollback.

## RAM and runtime behavior

Static DRAM contains initialized data, BSS and retained uninitialized
data. Static allocation reduces the memory available to the first heap.
Moving a buffer to a permanent heap allocation can reduce the static
total while using the same amount of RAM plus allocator overhead.
The [storage map](STORAGE_MAP.md) covers flash-backed records separately.

The [purifier defaults](../sdkconfig.defaults) run Wi-Fi, non-interrupt
FreeRTOS and ring-buffer code from flash where configured. Code needed
when the flash cache is unavailable must still fit in IRAM. Use the
DRAM and IRAM totals from the selected build's size report because
controller reservations affect the available regions.

During commissioning, Wi-Fi traffic, Bluetooth LE and Cloud TLS share
memory. Check the free heap, largest free block and task stack margins
under the load being tested. The [BLE configuration](BLE_SIZE_STUDY.md)
and [service policy](SERVICE_LIFECYCLE.md) explain when memory can be
released. The [robot diagnostics](../robot/docs/BENCH_DIAGNOSTICS.md#reading-memory-samples)
describe the corresponding UART samples. A static size report cannot
prove that runtime allocations succeed.

## Configuration decisions

* **Purifiers.** The [product fragment](../tools/product_catalog.py)
  enables MIIO extensions and Xiaomi BLE, suppresses CHIP log output and
  omits the ESP-IDF error-name lookup table. [Operating Profiles](OPERATING_PROFILES.md)
  shares EP1. Capacity remains at 13 slots to preserve the SDK group table. The
  [cluster inventory](../tools/matter_clusters.py) excludes Scenes Management,
  Level Control and Color Control in both configurations.
* **Diagnostics.** The purifier build keeps selected error logs and the
  [diagnostic journal](DIAG_JOURNAL.md). A panic restarts the ESP32
  without a UART register dump or backtrace. The partition named
  `coredump` holds Matter storage. [MJSTG1 FULL](../robot/README.md)
  uses its own console and [watchdog](../robot/docs/TASK_WATCHDOG.md)
  reporting, with panic output enabled.
* **Connectivity.** Purifiers use Wi-Fi station mode with no DHCP server.
  MJSTG1 FULL enables SoftAP and DHCP for setup. NimBLE acts as a
  peripheral. The [purifier coordinator](../main/ble_coordinator.c)
  shares it between Matter and supported Xiaomi BLE advertisements.
* **Matter capacity.** The configurations allow eight fabrics and three
  group keys per fabric. Purifier event buffers hold 1,024 critical,
  512 informational and 512 debug bytes. Changing storage limits also
  affects the [NVS sizing model](../tools/nvs_sizing.py).
* **Libraries.** Purifiers use picolibc. Directory operations are disabled
  in VFS and the verifier checks that `MBEDTLS_FS_IO` stays off. The
  configuration check requires `CONFIG_MBEDTLS_GCM_SUPPORT_NON_AES_CIPHER=y`
  for Matter AES-CCM sessions with this ESP-IDF configuration.

## 64-bit and floating-point formatting

Use `decimal_u64()` and `decimal_i64()` from [decimal64.h](../main/decimal64.h)
for 64-bit integers. The [format check](../tools/check-printf-formats.py)
enforces the portable subset across shared, product and robot sources.
It rejects integer length modifiers `ll`, `hh`, `j`, `z`, `t` and `q`,
positional arguments and macros that expand to unsupported forms.
For a build using the reduced newlib formatter, the 3H verifier also
checks that both floating-point conversion routines are linked. The
JSON codec needs decimal sensor values in both directions.

## How the budget is enforced

Both verifiers check the partition table, signed application fit,
signature, product and Matter package. Their additional checks differ.

| Profile | Verifier | Additional checks |
| --- | --- | --- |
| Purifiers | [verify-firmware.py](../tools/verify-firmware.py) | Boot confirmation and storage symbols, NVS wrappers, factory data, cluster and BLE linkage, static size accounting, identity of the five models, extracted OTA payload and rejection of a corrupted copy. Also creates the Xiaomi file. |
| MJSTG1 FULL | [verify-rvc-release.py](../tools/verify-rvc-release.py) | Physical UART, owner setup provider, Cloud, control and OTA options, absence of lab providers and test-only diagnostics |

For the report on a particular version use the artifacts from that build.
The [validation guide](VALIDATION.md) distinguishes file checks from
simulator runs and physical operation.
