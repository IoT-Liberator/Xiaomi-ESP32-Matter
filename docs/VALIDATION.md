# Validation

A dated record of verification runs, kept as it was written. Figures in older entries describe
the build of their day: in particular the 1,966,080-byte slot belongs to a project partition
layout that is no longer built. Current limits are in [SIZE_BUDGET.md](SIZE_BUDGET.md).

## Commit preparation — 2026-10-20

Fresh local verification of the integrated working tree on macOS, branch
`feat/mb3-ascii-transport`. No purifier was connected or accessed, no firmware was
flashed, and no Xiaomi backend session was opened.

| Command | Exit | Result |
|---|---:|---|
| `CC=clang ./tools/run-host-tests.sh` | 0 | All 16 Python tests and 18 C/C++ suites pass |
| `CC=clang ./tools/run-host-tests.sh --sanitize --coverage` | 0 | ASan/UBSan pass; all enforced coverage gates pass |
| `./tools/lint.sh` | 0 | clang-format passes |
| `./tools/build-firmware.sh` | 0 | `Project build complete.` |
| `python3 tools/verify-firmware.py` | 0 | Signature, OTA identity/payload and corruption rejection pass |
| `git diff --cached --check` | 0 | Staged source, tests, documentation and patch formatting pass |

The installed SDK exports used for both firmware commands were:

```sh
. "$HOME/.espressif/3h-sdk/esp-idf-v5.5.5/export.sh"
. "$HOME/.espressif/3h-sdk/esp-matter-v1.6/export.sh"
./tools/build-firmware.sh
python3 tools/verify-firmware.py
```

Exact SDK commits and the already-installed broker patch passed the build helper's
checks before and after compilation. The existing private signing key was retained.
All **71 source/configuration hashes** in `build-matter/source-sha256.json`
were independently compared to the current repository files and match.

Portable modules report **96.89%** aggregate line coverage; parser **97.90%** and
mapping **97.70%**. Cloud modules report **96.18%** aggregate line coverage. Broker
coverage remains as recorded below. No source or test assertion changes were needed.
Generated LLVM profiles are ignored; a scoped Git attribute preserves required
blank context-line whitespace in the SDK's unified diff.

Fresh verifier output:

```json
{
  "version": "0.7.0",
  "version_number": 7000,
  "vendor_id": "0xFFF2",
  "product_id": "0x8001",
  "ota_header": "version, identity, size and SHA256 verified",
  "app_descriptor": "project and version verified",
  "signed_app_bytes": 1638388,
  "ota_slot_bytes": 1966080,
  "slot_free_bytes": 327692,
  "app_sha256": "0338992f58ca375bdbc0ac9a1fcd308498edea7303902a40d33390ce64c7a579",
  "ota_sha256": "4bfe8faefc6c520286ce105079799efe2dd1885f1b79c4b12c8f79ab2c1736cf",
  "signature": "valid",
  "corrupted_signature": "rejected",
  "ota_payload": "matches signed app",
  "hardware_validation": "not performed"
}
```

Public build outputs remain under ignored `build-matter/`. Host output and IDF
logs are retained locally in `build/host-validation.log`,
`build/firmware-idf-stdout.log` and `build/firmware-idf-stderr.log`.
Signing keys, provisioning data and build outputs are excluded from the commit.
Upstream `SEC_CERT_DAC_PROVIDER` Kconfig choice warnings remain nonfatal.
Hardware commissioning, UART timing/interlocks, runtime resources and OTA
apply/rollback still require the separately authorized [HIL campaign](HIL_TESTING.md).

## Retained 0.7.0 evidence — 2026-09-10

The [shared broker](WIFI_BROKER.md) is active: endpoint-0 Matter Network Commissioning,
checked journal/fabric recovery, station ownership and coherent LAN/Cloud enrollment publication.
The native ELF contains the real driver and strong boot/finalization/recovery hooks. This is
local software validation, not physical purifier or Xiaomi Home qualification.

### Final native image

Pinned ESP-IDF 5.5.5 / ESP-Matter 1.6 / CHIP, plus the nine-file broker patch described in
`sdk-patches.json`. SDK before/after hashes are checked by setup/build, including after compilation.
All **71 source/configuration entries** match the delivered build mirror and current files.
The patch and patch manifest are included in that count. Both OTA slots are retained.

- Version: **0.7.0 / 7000**; development VID `0xFFF2`, PID `0x8001`.
- Signed app: **1,638,388 bytes**; slot: **1,966,080 bytes**;
  remaining: **327,692 bytes** (320 KiB).
- App SHA256: `0a69bdc6e1071e598aca6221befb245c67b3db8e80c883421c28605199304416`.
- OTA SHA256: `48da3c2f1e5bf7c7057b1db5082f0b38c2f65fc807e8b5776431939ec22675cb`.
- Existing-key signature validation passes; a corrupted image is rejected. OTA payload matches
  the signed app; container identity/version/size/hash and app descriptor are checked.
- Effective config checks pass, including rollback, signed updates, factory commissioning and
  rejection of IDF BLOCK3 anti-rollback writes that would overlap Xiaomi identity.

The signed image has the same padded size as 0.6.0. This does not mean the broker is inactive:
strong linked symbols and source/build readback establish the new code's inclusion. Largest
compiler-reported local frame in the four broker/enrollment modules is **1,104 bytes**, in the
reset hook. This is not cumulative stack usage or a runtime high-water measurement.

### Host validation

`./tools/run-host-tests.sh --sanitize --coverage` passes **16 Python tests and 18 C/C++ suites**.
`./tools/lint.sh`, shell syntax checks and `git diff --check` pass.

| Module | Line coverage | Branch coverage |
|---|---:|---:|
| Broker core | 89.11% | 77.17% |
| Production NVS adapter | 100.00% | 100.00% |
| Production platform driver with fake SDK | 88.16% | 66.00% |
| Shared enrollment | 100.00% | 78.57% |

Portable protocol/model modules total 96.89% line coverage. Cloud codec/session/worker/report
coverage is separate from native TLS/Cloud runtime. The MIIO dispatcher has its own fake-UART
fixture and is not included in the portable coverage aggregate.

Broker fixtures include 42 interruption prefixes, 24 uncertain writes, 4,096 single-bit
corruptions, NVS API errors, ten platform scenario groups, 15 joint receipt recovery boundaries,
two uncertain decisions, saved-network and same-SSID password changes, stale IP/IPv6 events,
scan/connect deadlines, removal, migration and concurrent enrollment leases. OTA regressions
retain legacy backups while pending, require completed local broker recovery before validation,
and hold commissioning until checked postvalidation cleanup. Four patch-installer tests exercise
the actual installer; three actual-rsync tests cover stale-object build staging.

The platform fixture executes production driver code with fake SDK/radio. FabricTable persistence
is simulated in joint fault cases; the real SDK patch is source-reviewed and compiled. NVS API
fixtures do not emulate flash allocation, wear, garbage collection or physical power cuts.

### Independent reviews and evidence

Two bounded independent reviews completed on the final source hashes:

- `wifi_broker_review`: journal/core, platform, joint SDK receipt/recovery and OTA migration.
- `ascii_implementation_review`: platform, enrollment, LAN/Cloud coordination, startup and OTA readiness.

Both report no remaining P0–P2/blocking finding within their scopes. All 17 recorded source/test/
patch identities were read back against the final files. Reviewer reports describe the boundaries
of their checks; they are not a full repository security audit.

Public evidence is in workspace `Exports/wifi-broker-0.7.0-2026-09-10`: app/OTA, verification,
source and review hashes, SDK patch, host/native logs, coverage, local stack frames and linked
symbols. Previous evidence remains in `Exports/wifi-broker-foundation-2026-09-09` (inactive core,
65 entries) and `Exports/cloud-0.6.0-2026-09-09` (OTS checkpoint, 61 entries). Those images and
reviews do not describe the current 0.7.0 source set.

### Remaining scope and qualification

Xiaomi BLE registration/login, verified application framing/result/binding semantics and shared
advertising/GAP coordination remain software gaps. No FE95 authentication stub is advertised.
Complete Cloud diagnostics/events/account lifecycle and remote OTU fallback remain unfinished.
Matter is the active credential producer; LAN and Cloud consume the broker's committed enrollment.
The separately discussed dynamic-only commissioning-window policy is not implemented here.

Interrupted UpdateNOC inherits the SDK policy of deleting the affected fabric; restoring its
old operational identity is not promised. NVS flash-level durability, free-entry capacity,
full-reset power-failure behavior, cumulative stack, peak heap and radio coexistence need device
qualification. No firmware was flashed, physical test run, cloud session opened, credential
extracted or eFuse programmed during this implementation.

## Fix pass — 2026-10-27

PR #7, `feat/mb3-ascii-transport`. Items 1–7 are separate ordered
fix commits, followed by the structural refactor and low-priority cleanup. No push, device
access, signing-key replacement, provisioning-data change or release-version bump occurred.

Final validation on the completed source tree:

| Exact command | Exit | Result |
|---|---:|---|
| `CC=clang ./tools/run-host-tests.sh` | 0 | 17 Python tests and 21 C/C++ test executables pass |
| `CC=clang ./tools/run-host-tests.sh --sanitize --coverage` | 0 | ASan/UBSan and every enforced per-source coverage gate pass; the runner exports `CXX=clang++` |
| `./tools/lint.sh` | 0 | clang-format passes |
| `. "$HOME/.espressif/3h-sdk/esp-idf-v5.5.5/export.sh"` | 0 | Pinned IDF environment exported |
| `. "$HOME/.espressif/3h-sdk/esp-matter-v1.6/export.sh"` | 0 | Pinned ESP-Matter environment exported |
| `export MATTER_BUILD_STAGE=/tmp/airpurifier-pr7-fix-502` | 0 | New, owned build mirror selected |
| `./tools/build-firmware.sh` | 0 | Signed ESP32 build complete; pinned SDK and patch hashes verified before/after compilation |
| `python3 tools/verify-firmware.py` | 0 | Effective configuration, identity, signature, payload and corrupted-signature rejection pass |
| `git diff --check` | 0 | Final patch whitespace passes |

The initial default build-stage attempt exited 1 because an existing directory lacked the
ownership marker; it was left untouched. An intermediate build compiled successfully but
exited 1 at `Source changed during build: main/CMakeLists.txt` because item 9 edits overlapped
that build. The final isolated build above completed after source edits stopped. All 79
recorded source/configuration hashes were independently recomputed against the repository
and match. Documentation-only finalization and commit squashing do not alter those inputs.

Portable enforced sources report **97.00%** aggregate line coverage, Cloud sources **96.18%**,
and broker sources **100%**. Additional sanitizer-backed production-policy/controller fixtures
report `ota_identity.c` **100%** (portable identity policy), `matter_ota.cpp` **91.82%** (driver
with fake SDK/UART dependencies), and `purifier_automation.cpp` **89.68%**. Identity persistence,
flash/signature operations and real BDX/radio/reset behavior still require hardware evidence.

Regressions cover older signed identity advertised as newer, equal-version rejection,
project/unterminated-descriptor mismatch, identity rejection before SDK Apply, failed/Idle
lease release after deferred cleanup, custom-timer cancellation, bounded UART apply waits,
apply watchdog behavior, commit-marker key lifetime across both storage calls, a UART update
injected immediately before snapshot locking, retained guard arming for SET/action only,
Cloud/third-party LAN OTA rejection, outgoing read-only write rejection, and extracted
external-auto/schedule transitions. Existing assertions were preserved or translated to the
canonical snapshot API when the obsolete endpoint facade was removed.

The regenerated SDK patch was also applied with `git apply --check` to a temporary tree of
the pristine pinned CHIP files; all resulting hashes match `sdk-patches.json`. The host
regression compiles the patch's actual `ClearCommitMarker()` body under ASan/UBSan and checks
that both calls use `g/fs/c`.

Final verifier output:

```json
{
  "version": "0.7.0",
  "version_number": 7000,
  "vendor_id": "0xFFF2",
  "product_id": "0x8001",
  "ota_header": "version, identity, size and SHA256 verified",
  "app_descriptor": "project and version verified",
  "signed_app_bytes": 1638388,
  "ota_slot_bytes": 1966080,
  "slot_free_bytes": 327692,
  "app_sha256": "650a78b480b000e0c979b6b10528fa3a5204fbdf2c33aa447afc1a9829b49a8f",
  "ota_sha256": "ac9d178fbc8f6bad73741d4a5ed74c9d36685930188980589eadf5518577b56c",
  "signature": "valid",
  "corrupted_signature": "rejected",
  "ota_payload": "matches signed app",
  "hardware_validation": "not performed"
}
```

Local logs: `build/fixpass-host.log`, `build/fixpass-coverage.log`, `build/fixpass-lint.log`,
`build/fixpass-sdk-export.log`, `build/fixpass-firmware.log`, `build/fixpass-verify.log`, and
`build/fixpass-new-coverage.txt`. Build products and logs remain ignored. The stock UART grammar,
model-specific curated map and pending physical qualification remain distinct contracts.

## Follow-up fix — 2026-10-27

PR #7 delta follow-up on `feat/mb3-ascii-transport`. Read the complete
`review-delta.md` before editing. No push, device access, signing-key modification,
provisioning-data change or release-version change was performed.

Finding status:

- **P2 snapshot regression — fixed.** `link_ok` again includes
  `!protocol.readback_required` under the same UART mutex as cache/reference-clock capture.
  The real wrapper/protocol/map/bridge regression covers both idle RX loss and confirmed
  peer reset, unsolicited telemetry that repopulates the cache while the link stays
  unavailable, and a matched power+mode core GET that finally restores availability.
- **Item 5 — fixed.** Scalar mapping reads capture cache entries and reference clocks with
  the existing locked snapshot API; diagnostics capture their reference clock under their
  own UART lock. Toggle, buzzer, fallback-mode confirmation and Cloud freshness all consume
  those captured clocks. No freshness consumer subtracts an independently sampled clock
  from UART cache/diagnostic timestamps. Millisecond-wrap and true-expiry checks remain.
- **Item 9 — partial.** The remaining stock BLE dump literal cannot be confirmed: there is
  no stock UART capture in this repository, and device access was prohibited. Preserve the
  existing bytes rather than guess. `docs/HIL_TESTING.md` records the missing evidence and
  exact capture/provenance needed. The parser fixture establishes current output only.
- **OTA test-quality gap — fixed within host/artifact scope.** Compile the production
  `ota_identity_prepare()` and `ota_identity_candidate_valid()` against fake NVS/descriptor
  APIs. Exercise open/set/commit/read errors, missing/short/oversize records, invalid identity
  and current-version mismatch. The actual `app_main()` startup loop confirms a matching
  candidate only after its existing health gates; missing identity, failed storage reads,
  unavailable Matter/broker/readback or desynchronization reach rollback. This simulates
  reboot entry and records the production confirmation/rollback API decisions; it does not
  establish physical reboot or flash durability. Signed-image validation is the real
  artifact verifier below, not the host Boolean image-processor stub.
- **BDX test-quality gap — fixed within fixture scope.** The fake processor now queues an
  Abort operation that closes simulated image resources. Assert maintenance remains owned
  before and after Abort work, and release only on the deferred timer. Exercise both pinned
  BDX orderings (timeout: Abort before Idle; error cleanup: Idle before Abort). This is a
  driver/event-queue fixture, not execution of the full SDK BDX stack on hardware.
- **Coverage gap — fixed.** Merge identity/boot/OTA/controller profiles and objects into the
  standard report and enforce the unchanged 80% per-source line threshold on all four
  modules. No existing assertion or coverage threshold was weakened or removed.

Final gate commands/results:

| Exact command | Exit | Result |
|---|---:|---|
| `CC=clang CXX=clang++ ./tools/run-host-tests.sh` | 0 | All Python and C/C++ fixtures pass |
| `CC=clang CXX=clang++ ./tools/run-host-tests.sh --sanitize --coverage` | 0 | ASan/UBSan pass; every enforced per-source coverage gate passes |
| `./tools/lint.sh` | 0 | clang-format passes |
| `. "$HOME/.espressif/3h-sdk/esp-idf-v5.5.5/export.sh"` | 0 | Pinned IDF environment exported |
| `. "$HOME/.espressif/3h-sdk/esp-matter-v1.6/export.sh"` | 0 | Pinned ESP-Matter environment exported |
| `export MATTER_BUILD_STAGE=/tmp/airpurifier-pr7-followup-502` | 0 | Isolated owned source mirror selected |
| `./tools/build-firmware.sh` | 0 | Signed ESP32 build complete; pinned SDK/patch checks pass before and after compilation |
| `python3 tools/verify-firmware.py` | 0 | Effective config, identity, signature, OTA payload and corrupted-signature rejection pass |
| `git diff --check` | 0 | Patch whitespace passes |

Standard merged coverage: **96.21%** lines over 13 enforced sources. New gates report
`ota_identity.c` **100%**, `app_main.c` **97.96%**, `matter_ota.cpp` **91.82%** and
`purifier_automation.cpp` **89.68%**. Parser **97.92%**, mapping **98.40%** and bridge
**100%**. RPC remains separately reported; fake SDK/platform coverage is not hardware proof.

Negative checks used temporary source copies, never edits to the repository:
`python3 build/followup-regression-check.py` exits 0 only when each restored defect fails.
Removing the readback barrier fails the real bridge test; sampling diagnostics before
locking fails the concurrent GET assertion; using the tick's earlier clock fails fallback
confirmation after a newer readback. Each defective executable terminated with SIGABRT
(return code -6); all three corrected fixtures pass the normal and sanitizer gates.
Initial test-fixture compilation attempts exited 1 for missing `size_t` and lifecycle
API declarations; those fixture headers were corrected before the final passing gates.

Logs and local negative-check script remain ignored in `build/followup-{host,coverage,lint,
sdk-export,firmware,verify,regression}.log` and `build/followup-regression-check.py`.

Final signed-artifact verification (no hardware validation):

```json
{
  "version": "0.7.0",
  "version_number": 7000,
  "vendor_id": "0xFFF2",
  "product_id": "0x8001",
  "ota_header": "version, identity, size and SHA256 verified",
  "app_descriptor": "project and version verified",
  "signed_app_bytes": 1638388,
  "ota_slot_bytes": 1966080,
  "slot_free_bytes": 327692,
  "app_sha256": "45b57e33338a6b6c2c8d93ff78a5b317709273694e1047ada019fab955552108",
  "ota_sha256": "1ce2907aa94f911627e269200ed54a03fd539264d0315843f933249dd83ee6f1",
  "signature": "valid",
  "corrupted_signature": "rejected",
  "ota_payload": "matches signed app",
  "hardware_validation": "not performed"
}
```

All **79 source/configuration hashes** in `build-matter/source-sha256.json`
were independently recomputed against the final repository and match. The signed application
is **1,638,388 bytes**, leaving **327,692 bytes** in the OTA slot. Source version remains
**0.7.0 / 7000**. No device was flashed or accessed.

## Size-reduced configuration — 2026-11-28

Branch `feat/slim-image`. Every figure below was measured by the build workflow on the project's
runners; nothing was built locally, and no device was flashed, connected or accessed. The account
of each change is in [SIZE_BUDGET.md](SIZE_BUDGET.md).

| Check | Where | Result |
|---|---|---|
| `./tools/lint.sh` (clang-format 18) | run 46092732550 | pass |
| `CC=clang CXX=clang++ ./tools/run-host-tests.sh --sanitize --coverage` | run 46092732550 | pass, including the new decimal, printf-format, size-budget, configuration-check and queue-storage tests; every per-source coverage gate passes |
| `./tools/build-firmware.sh`, `tools/verify-firmware.py`, default image | run 46092732550 | signed 1,441,780 bytes, raw 1,387,889, static DRAM 106,072 of 124,580, static IRAM 81,611 of 131,072 |
| `tools/check-sdkconfig.py` | run 46092732550 | 196 of 196 requested options of the default image are effective |
| `tools/check-mcu-link-symbols.py` for both images | run 46092732550 | pass |
| `./tools/run-host-tests.sh`, `python3 -m unittest tests/product_catalog_test.py` | macOS, locally | pass |

The signed default image fits the 1,441,792-byte application slot of the stock layout with no
spare 64 KiB step: 1,441,780 bytes is the largest signed size that fits. The raw default image
can grow by 53,823 bytes before that changes. In this project's
own 1,966,080-byte slots 524,300 bytes remain.

Verifier output for the default image of run 46092732550 (container, descriptor and hash lines omitted: the workflow signs with
a key generated for the run):

```json
{
  "version": "0.7.0",
  "version_number": 7000,
  "vendor_id": "0xFFF2",
  "product_id": "0x8001",
  "signed_app_bytes": 1441780,
  "ota_slot_bytes": 1966080,
  "slot_free_bytes": 524300,
  "raw_image_bytes": 1387889,
  "static_dram_bytes": 106072,
  "dram_bytes": 124580,
  "static_iram_bytes": 81611,
  "iram_bytes": 131072,
  "stock_slot_bytes": 1441792,
  "stock_slot_largest_signed_bytes": 1441780,
  "stock_slot_headroom_bytes": 0,
  "raw_growth_before_slot_limit_bytes": 53823,
  "raw_growth_before_next_step_bytes": 53823,
  "signature": "valid",
  "corrupted_signature": "rejected",
  "ota_payload": "matches signed app",
  "hardware_validation": "not performed"
}
```

Not validated: anything on hardware. In particular BLE commissioning with the peripheral-only
NimBLE configuration, WPA2 and WPA3 association, the cloud TLS login, OTA, the output of the
size-reduced formatter on the target, the silent restart after a panic and Wi-Fi throughput with the Wi-Fi code
in flash remain to be checked in the [HIL campaign](HIL_TESTING.md).

