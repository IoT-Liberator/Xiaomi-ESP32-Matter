# ASCII transport implementation evidence

Date: 2026-09-09. Local branch: `feat/mb3-ascii-transport`.
This milestone replaces the binary prototype with a buildable, host-tested UART
transport. It does not complete Matter commissioning, real clusters or hardware HIL.

## Delivered behavior

- Fixed-storage CR-line parser with quote-aware scalar validation, bounded batches,
  overflow/partial-line discard, and separate property/event namespaces.
- Poll-driven GET, SET and argument-free ACTION requests with correct result grammars,
  identity matching, 4000 ms enqueue-to-completion budgets and a bounded queue.
- Adjacent-only coalescing, 2 requests/second dispatch ceiling, queued expiry without
  polling, and cancellation of unsent requests on ambiguous communication failure.
- Passive failure latch: telemetry is still accepted, but ambiguous late responses
  cannot trigger new commands. Lifecycle commands remain explicitly unavailable.
- Typed core mb3 cache/controls, valid/unknown state flags and timestamped telemetry.
  Successful SET acknowledgement never fabricates reported state.
- UART1 task on GPIO17/16, serial event/error handling, 60-second core snapshots and
  configurable compatibility heartbeat 13:9=60 at 60 seconds.
- ESP-IDF component dependencies and a non-overlapping development partition table.
  SNTP now uses the real LWIP server-count setting and nondeprecated DHCP API.

See [MIOT_PROTOCOL.md](MIOT_PROTOCOL.md) for limits and supported commands.

## Verification

| Check | Result |
|---|---|
| Protocol regressions | Pass |
| MB3 mapping regressions | Pass |
| Existing SNTP host tests | Pass |
| AddressSanitizer + UndefinedBehaviorSanitizer | Pass, no diagnostics |
| Protocol line coverage | 97.79% (531/543 lines) |
| Mapping line coverage | 99.04% (103/104 lines) |
| Protocol / mapping function coverage | 100% / 100% |
| Required minimum line coverage | 80% per module, enforced by host script |
| clang-format and `git diff --check` | Pass |
| ESP32 native build | ESP-IDF v5.4.1, success |
| Independent review | Two reviewers; identified fixes verified; no outstanding findings |
| Hardware / chip-tool / commissioning | Not run; not claimed |
| Remote GitHub Actions | Workflow updated, not run or claimed green in this session |

Regressions exercise split/batched input, escaping, invalid/scalar bounds, 21-property
notifications, cache saturation, mixed-status reads, zero-valued state, namespace
separation, queue overflow/expiry, lost polling, TX failure, late/mismatched responses,
timer wraparound, coalescing order, metadata validation and command allowlists.

Both reviewers independently identified queued requests stranded when polling stops.
The fix moves expiry into `tick()` and cancels remaining queued requests on desync
without overwriting the active callback payload. Review also caught cross-property
reordering through coalescing; coalescing now only replaces an adjacent tail update.
A final negative-zero BLE-version parsing edge case was fixed and reviewed separately.

The native compiler emits stack-usage files under `build/esp-idf/main/`. The largest
individual frames are approximately 2.9 KiB (result parser) and 2.8 KiB (dispatcher).
The UART task has a 12 KiB stack; the main task has 8 KiB. These are static/compiler
checks, not measured runtime high-water marks. The SDK's Bluetooth Kconfig parser
warning about `visible if` remains upstream; no application compile error remains.

## Binaries and reproducibility

`build/airpurifier_3h_transport.bin` is **327760 bytes** (0x50050), fitting the
0x160000-byte development app slot. This size excludes a real Matter stack and does
not establish that future Matter+OTA images fit the stock layout.

Binary SHA256:

`ae3485bb4353ab97ddc5c0107e7f082cc21676756479ca275dc65e55ded9d839`

The binary, ELF, coverage report, build log and `verification.json` with exact source
hashes are retained in `../Exports/implementation-2026-09-09/` relative to the repo.
The original 4 MiB dump's hash was rechecked and is unchanged. Original Ghidra data
was not modified by this implementation.

Reproduce with:

```sh
./tools/lint.sh
CC=clang ./tools/run-host-tests.sh --sanitize --coverage
# Install/export ESP-IDF tag v5.4.1 and its esp32 toolchain, then:
idf.py build
```

The root placeholder esp-matter manifest has been replaced by a recognized
`main/idf_component.yml` requiring IDF 5.4.1. No ESPHome runtime source was copied.
The `.bin` is an application image, not a 4 MiB replacement dump, signed OTA payload
or safe stock-layout update recipe. The development partition table does not retain
the original NVS/otadata arrangement. No flash command was executed.

## Remaining implementation work

Real Matter endpoints/callback scheduling, Wi-Fi and BLE commissioning, persisted
fabric/network identity, network-state/time mapping, coherent timezone handling,
full property/event reporting, reset/commissioning policy, conservative resync after
link faults, and OTA/partition migration remain open. The endpoint functions in this
milestone are logging adapters over the confirmed-state cache.

The current firmware leaves network state `unprov`, provides zero time until SNTP
is valid, logs events and declines reboot/restore/factory/update/echo operations.
Its startup identity values are not persistent. These deliberate prototype limits
must be addressed and verified on the owner's device before a drop-in claim.
