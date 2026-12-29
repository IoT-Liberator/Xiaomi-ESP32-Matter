# Cooperative Auto resource measurements

The purifier and MJSTG1 FULL use the same [stock partition table](../partitions-stock.csv).
Each application slot holds 1,441,792 bytes. The last valid padded and signed
length is 1,441,780 bytes, with a 68-byte signature block. Compare raw sizes
to see growth within a padding step. Only the signed application has to fit
the slot. The [size budget](SIZE_BUDGET.md) describes the accounting.

## Test configuration

The initial 9003 baseline is `f5c303e8ed645d6a1528f5b4f8e1c9d0204f7062`.
Use the [build guide](BUILDING.md), disposable development identities,
the version selected by `tools/release-version.py --defaults` and the
[pinned SDK](../sdk-versions.json). The measured target is ESP32 with
Xtensa GCC 15.2.0, ESP-IDF 6.0.3 and the repository's ESP-Matter patches.
The initial measurements use version 0.9.3 (9003). No image was installed.
The default companion update and the simulated cooperative controller have
independent revisions.

## Measured images

The [current 0.9.4 build](#operating-profiles-on-094) uses the source defaults.
Earlier measurements below retain the version used for each experiment.

The five purifiers share a single binary. Values are bytes.

| Target | Raw image | Signed app | Final padding | Static DRAM | IRAM |
| --- | ---: | ---: | ---: | ---: | ---: |
| Purifier baseline | 1,437,793 | 1,441,780 | 3,788 | 118,068 | 81,467 |
| Purifier with Cooperative Auto | 1,435,833 | 1,441,780 | 5,748 | 118,132 | 81,467 |
| MJSTG1 FULL baseline | 1,436,417 | 1,441,780 | 5,164 | 102,676 | 83,067 |
| MJSTG1 FULL with shared changes | 1,435,901 | 1,441,780 | 5,680 | 102,676 | 83,067 |

Both initial applications fit. Each leaves 12 bytes outside the signed
image. The purifier uses 1,960 fewer raw bytes and 64 more static DRAM
bytes. Its verifier estimates 5,879 bytes of raw margin. Headers, alignment and the
digest consume 131 of those bytes. The last zero-filled segment in the
signed file is 5,748 bytes long. A different section layout can change
alignment, so remeasure after each change. To read the padding, walk the
segment count in byte 1 starting at offset 24. Each segment has two
little-endian 32-bit words (address and length), followed by that many
bytes. The last segment has address zero. Exclude its header and the
trailing checksum, digest and signature.

Both signature checks and both Matter OTA payload comparisons passed.
The purifier verifier also rejected a deliberately corrupted signature
and confirmed all 252 requested SDK options. Matter packages are 1,441,862
bytes and Xiaomi packages are 1,441,784 bytes. The transport headers and
CRC stay outside the application slot. The partition warning for the
separate 0x13000-byte `test` partition does not apply to either OTA slot.

An additional diagnostic build with `CONFIG_MCU_MIIO_EXT=n` linked
successfully. It used 1,381,825 raw bytes, 116,340 static DRAM bytes and
81,383 IRAM bytes. Its ELF has no `miot_ext_`, `stm32_update_` or `air_`
symbols. The normal five-model image above includes the extensions.
In esp-emu the extension-disabled 3H rejected private LAN requests and
sent no Cooperative Auto commands on the simulated UART.

The purifier ELF contains a 367-byte Xiaomi DER root and
`mbedtls_x509_crt_parse_der_nocopy`. CHIP supplies the Base64 functions
for text protocols. The linked ELF contains no mbedTLS PEM or Base64
functions.

## Endpoint and MCU progress update for 0.9.4

The experimental selector build used `-DPROJECT_VER=0.9.4` and
`-DPROJECT_VER_NUMBER=9004`. A temporary verifier copy expected that version.
The repository defaults and partition table stayed unchanged. The normal
purifier image measured 1,435,885 bytes raw (+52 relative to the Cooperative
Auto row above) and 1,441,780 bytes signed with 5,696 bytes of final padding.
Static DRAM and IRAM stayed at 118,132 and 81,467 bytes. The 12 bytes
outside the signed file cannot accommodate another padding step.

The [descriptor probe](../sim/purifiers/descriptor_probe/README.md) ran in
separate diagnostic images. All five profiles matched the [selector fixture](../tests/fixtures/purifier_endpoints_9004_selectors.json)
in normal, safe and internal-switch builds. The 3H single-particle variants
and the 4 Pro H44 run before and after registration brought the total to 19
snapshots across 18 runs. In a separate simulated 3H transfer, the normal
image reported `installing 100 0 1` followed by `idle 100 0 4` (phase, percent,
result, boot). This exercises the install status independently of the probe.

## Operating Profiles on the five purifiers

The [Operating Profiles server](OPERATING_PROFILES.md) and its predecessor
were built with identical local version overrides `0.9.5` and `9005`.
The baseline is the experimental 9004 selector implementation rebuilt with those overrides.
The comparison uses normal signed ESP32 builds, excluding diagnostic probes.
Both retain 13 dynamic slots and 48 group entries per fabric.

| Bytes | Previous selectors | Operating Profiles | Change |
| --- | ---: | ---: | ---: |
| Raw application | 1,435,885 | 1,408,157 | −27,728 |
| Zero-filled final segment | 5,696 | 33,424 | +27,728 |
| Signed application | 1,441,780 | 1,441,780 | 0 |
| Static DRAM | 118,132 | 115,012 | −3,120 |
| IRAM | 81,467 | 81,467 | 0 |

All 252 requested SDK options matched. Signature verification succeeded
and rejected the modified signature. The two stock slots still have
12 bytes beyond the signed file. The increase in zero padding is inside
the signed file. It gives room for code growth subject to layout and
alignment. Removing the profile endpoints eliminates the two scene servers and permits
omitting the Scenes Management implementation.

The [setup exercise](../sim/purifiers/descriptor_probe/README.md) issued 19
local Invokes per boot on simulated mb3, including the 16 portable mobile
vectors. It verified the five Manage metadata entries, rejected a group
request, checked configuration after each result and verified persistent
preferences and startup behavior on the next boot. These synthetic provider
calls bypass real CASE transport and ACL evaluation. The normal image also
passed six Cooperative Auto tests with the paired MCU simulations.

The [Operating Profiles layout now used in 9004](../tests/fixtures/purifier_endpoints_9004.json)
matched 14 snapshots from 13 runs. All five profiles advertised EP0–3
both normally and in safe mode. Only normal mode included the new server
and its 11 attributes. PM1-only and PM10-only simulations and the two
4 Pro H44 snapshots left the endpoint identities unchanged. A replay of
the earlier 9004 captures still passed all 19 historical snapshots.

The sanitized command tests ran 1,764 cases with the pinned CHIP TLV
codec. The main host suite reported 95.07% line coverage for its measured
modules. This percentage excludes the separate C++ command harness.
See [HTTP coverage](#http-coverage) for the subsequent diagnostic accessor change.

### Binding and profile readback on 9005

A second development build used the same 9005 version overrides and identical
SDK configuration after separating overlapping Binding metadata, sharing
the channel definitions and simplifying [profile selection](../main/operating_assignment.h)
and [schedule encoding](../main/autocurve_state.c). The build recompiled
98 application objects. All 252 requested SDK options matched. The signature
check accepted the signed image and rejected a corrupted signature.

| Bytes | Initial Operating Profiles | Revised build | Change |
| --- | ---: | ---: | ---: |
| Flash code | 1,209,854 | 1,209,998 | +144 |
| Raw application | 1,408,157 | 1,408,301 | +144 |
| Zero-filled final segment | 33,424 | 33,280 | −144 |
| Signed application | 1,441,780 | 1,441,780 | 0 |
| Static DRAM | 115,012 | 115,012 | 0 |
| IRAM | 81,467 | 81,467 | 0 |

The verifier's raw growth estimate of 33,411 bytes includes 131 bytes for
format and alignment. Repacking the ELF with esptool reproduced the application
up to its 68-byte signature block. Extending just the merged flash text segment
in memory consumed all **33,280 bytes (32.5 KiB)** of final padding at the
same signed length. Adding four more bytes would require 1,507,316 bytes
including the signature, exceeding one slot by 65,524 bytes. This experiment
holds the other segments fixed. A new link can change their alignment.

The linker left 9,568 bytes of DRAM and 49,605 bytes of IRAM. The target
compiler returned the same [per-source sizes](#per-source-memory) as before.
The [heap samples](#internal-heap-and-stack-in-esp-emu) below predate this
rebuild. No live peer load was measured.

In the [Binding callback test](../tests/binding_client_test.cpp), battery
evidence received during a rename switched the subscription to 30/300 s
and the MCU lifetime to 330 s. A newer wired report for the same path
kept 5/60 s and 66 s. The [CHIP TLV tests](../tests/operating_commands_test.cpp)
also checked the selected and confirmed profiles separately and read both
actions of a disabled rule back from a saved record.

The rebuilt signed application passed the six paired Cooperative Auto
simulations across all five models. A separate 3H diagnostic image passed
19 local Invokes on each of two boots, including preference readback
after restart. Both runs used synthetic identities without a live Matter fabric.

### HTTP coverage

The [HTTP test](../tests/xiaomi_http_test.cpp) calls `XiaomiHttp::diagnostic()`
four times. The [MCU download test](../tests/stm32_update_fetch_test.cpp)
links the same reader without calling that accessor. With the old inline
definition, Apple Clang 21 emitted a zero-hash coverage mapping in the
download test. The shared profile contained only the instrumented hash
from the HTTP test. LLVM warned on both report and export.

The [reader implementation](../main/xiaomi_http.cpp) now defines the
accessor once under `XIAOMI_HTTP_DIAGNOSTICS`. Both tests produced matching
function hashes with counts of zero and four. The combined report retained
all four calls and measured 5,405 of 5,685 lines (95.07%) without a mismatch.

The purifier build excludes HTTP diagnostics and retained 33,280 bytes
of final padding. The MJSTG1 FULL 9003 comparison added 20 bytes of flash
code and left 5,660 bytes of final padding. Both signed lengths stayed
at 1,441,780 bytes. Static DRAM and IRAM stayed unchanged on both targets.

### Operating Profiles on 0.9.4

The unified purifier, MJSTG1 FULL and XDUMPER companion were rebuilt at
0.9.4 (9004). The purifier uses the [Operating Profiles layout](MATTER_ENDPOINTS.md).
These local builds use a temporary signing identity. No appliance was updated.

| Target | Raw bytes | Signed bytes | Final padding | Static DRAM | IRAM |
| --- | ---: | ---: | ---: | ---: | ---: |
| Five purifiers | 1,408,301 | 1,441,780 | 33,280 | 115,012 | 81,467 |
| MJSTG1 FULL | 1,435,921 | 1,441,780 | 5,660 | 102,676 | 83,067 |

The signed XDUMPER companion occupied 295,268 bytes. All three applications
passed signature and Matter payload checks. Both Xiaomi installation packages
passed payload and CRC checks. The OTA packages for the earlier 3H and 4 Pro
application names also passed signature and version checks. These figures
do not establish hardware or production signing compatibility.

The same signed 9004 purifier image passed all six paired ESP32 and STM32
simulations with the [cooperative MCU revision](../sim/cooperative/mcu-revision.txt).
They covered the five purifier profiles, including MCU power loss, ESP32
restart and a lost first session acknowledgement on the 3H. These simulations
used synthetic identities and did not exercise a live Matter fabric.

## CHIP capacity on the purifier

Read the effective values from the compiler invocation for
`main/matter_binding.cpp` in the staged `build/compile_commands.json`.
The numbers below were checked by compiling target arrays whose lengths
are the corresponding macros or `sizeof` expressions and inspecting
their symbols with `xtensa-esp32-elf-nm -S`.

| Resource | Count | Scope |
| --- | ---: | --- |
| Fabrics | 8 | `CHIP_CONFIG_MAX_FABRICS` |
| Binding entries | 32 | Shared table, 4 × 8 in `app/clusters/bindings/binding-table.h` |
| Secure sessions | 26 | `CHIP_CONFIG_SECURE_SESSION_POOL_SIZE`, shared with admins and commissioning |
| Concurrent operational setups | 4 | `CHIP_CONFIG_DEVICE_MAX_ACTIVE_DEVICES` |
| Concurrent CASE clients | 2 | `CHIP_CONFIG_DEVICE_MAX_ACTIVE_CASE_CLIENTS` |
| Exchange contexts | 8 | `CHIP_CONFIG_MAX_EXCHANGE_CONTEXTS` |
| Server subscriptions | 24 | `CHIP_IM_MAX_NUM_SUBSCRIPTIONS` |
| Server reads | 8 | `CHIP_IM_MAX_NUM_READS` |

The server pools hold `ReadHandler` instances. The outgoing `ReadClient`
objects use heap memory. An established subscription may keep a secure
session while no exchange is active. Eight sources therefore do not
require eight concurrent CASE handshakes. Retries, incoming commands,
commissioning and peer churn contend for the shared pools. A reconnect
storm can delay subscriptions even when eight steady-state clients fit.

The pinned CHIP implementation sizes its 808-byte binding table from
`CHIP_CONFIG_MAX_BINDING_ENTRIES_PER_FABRIC * CHIP_CONFIG_MAX_FABRICS`.
The older ESP-Matter `MATTER_BINDING_TABLE_SIZE` setting does not size this
table. Each entry is 24 bytes before the table's indices and metadata.
Eight peers with six individual cluster grants would need 48 entries.
An endpoint-wide grant with no cluster field uses one entry, subject to
the endpoint's access rules. See [source selection](BINDING_SOURCES.md).

## Per-source memory

On this target the subscription owner occupies 568 bytes including its
readings, labels and 184-byte path list. The maximum is 15 attribute paths
per endpoint, including measurement units, labels and power information.
The outgoing `ReadClient` is 232 bytes. Each registered source's UART
state is 132 bytes. Thus eight six-channel endpoints with established
subscriptions need 8 × (568 + 232 + 132) = 7,456 bytes of heap for these
objects. One temporary confirmation and its client add 208 + 232 = 440
bytes. Eight simultaneous confirmations add 3,520 bytes, for 10,976 bytes in total.
This worst-case estimate excludes allocation overhead, secure
sessions, packet buffers, discovery, network stack and controller traffic.
A local `Selection` is 200 bytes on the CHIP task stack. The compiler's
stack report lists 352 bytes for `matter_binding_poll`, 304 for
`NotifySubscriptionStillActive`, and 128 each for `air_decode` and
`air_result`. These are individual frames. Callers and callees also use
stack space.

## Internal heap and stack in esp-emu

Disposable diagnostic builds sampled `service_stacks_report` every five
seconds. Both used the same stock partition layout, fresh synthetic flash,
the original 3H controller pin, five seconds of boot and 33 seconds of
paired simulation. The readings below use `MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL`
and `uxTaskGetStackHighWaterMark`. Values are bytes.

| Purifier | Free at last sample | Minimum free | Largest block at last sample | CHIP stack spare | UART stack spare |
| --- | ---: | ---: | ---: | ---: | ---: |
| Baseline | 44,332 | 37,860 | 38,912 | 4,124 | 1,888 |
| Cooperative Auto | 45,404 | 38,948 | 38,912 | 4,116 | 1,872 |

Minimum free internal heap rose by 1,088 bytes. The largest free block
stayed at 38,912 bytes, or 86% of free heap in the new build.
Heap regions and allocator bookkeeping also affect this ratio. These
measurements cover an uncommissioned purifier. They leave the low-water
mark under eight real peers, CASE reconnects, simultaneous network traffic
and long-term fragmentation unmeasured.

### Eight-source allocation experiment

A separate diagnostic build used the same emulator pair and ran 16
allocation cycles on the CHIP task. Each cycle constructed eight `Source`
objects with all six channels, eight subscribe `ReadClient` objects and the
eight UART records through `air_bridge_bind`. It then constructed eight
`Confirmation` objects with eight read `ReadClient` objects before freeing
all 40 allocations. The test used the target constructors and allocator
without sending any requests.

| Sample | Internal heap free | Largest block |
| --- | ---: | ---: |
| Before first cycle | 45,396 | 38,912 |
| Eight sources | 37,784 | 36,864 |
| Eight sources and eight confirmations | 34,200 | 32,768 |
| After each cycle | 45,432 | 38,912 |

All 16 cleanup readings matched, 36 bytes above the initial sample.
Relative to this stable level, the eight sources used 7,648 bytes and
confirmations used another 3,584. The total of 11,232 includes 256 bytes
beyond the object sizes. Minimum free heap was 34,140 bytes and the CHIP
task had 4,116 stack bytes spare. This isolates allocation and cleanup. Active
sessions, packet handling and rediscovery remain separate workloads.

### Operating Profiles heap sample

The 9005 diagnostic run on simulated 3H reported 59,768 bytes free at
the last sample and a 52,752-byte low point. The largest free block was
53,248 bytes. CHIP and UART task stack margins were 4,124 and 1,876 bytes.
These are uncommissioned emulator readings. The previous table is a prior
development measurement and the two rows in it predate Operating Profiles.

## Local Matter data model in esp-emu

**Historical results before Operating Profiles.** The following captures
still include the selector endpoints. For the historical 9005 measurements of the current
profile server, see [Operating Profiles on the five purifiers](#operating-profiles-on-the-five-purifiers).

Before commissioning, a disposable diagnostic image read Descriptor
attributes and local measurements on the CHIP task. The probe called the
running data model provider's `ReadAttribute` with an `AttributeValueEncoder`.
The pinned Matter Python TLV reader decoded each attribute report. This
checks the device's local data model. It excludes over-the-air access
control, subscriptions and how a controller displays the sensors.

On the simulated 3H, the root `PartsList` was `[1, 2, 3, 4, 5, 8, 9, 10]`.

| Endpoint | Device type | Readback |
| --- | --- | --- |
| 1 | Air Purifier | `ClientList` contains PM2.5, PM1, PM10, TVOC, temperature and relative humidity |
| 2 | Air Quality Sensor `0x002C`, revision 1 | `ServerList` contains Descriptor, Identify, Air Quality, PM2.5, temperature and relative humidity |
| 3 | Electrical Sensor | Power Topology, Electrical Power Measurement and Electrical Energy Measurement |
| 4, 5, 8, 9, 10 | Mode Select | Descriptor and Mode Select |

Endpoint 2 returned PM2.5 of 54, temperature 2150 (21.5 °C) and relative
humidity 4000 (40%). Only this endpoint hosted the measurement servers.

On the 4 Pro, [synthetic H44 frames](../sim/cortexsim/test_paired.py) drove
the controller's sensor UART. On fresh flash, endpoint 2 reported PM2.5
of 20, temperature 2200 (22 °C) and relative humidity 4700 (47%).
After the sensor registration restart the same endpoint added PM1
(`0x042C`) and PM10 (`0x042D`), returning 5 and 80 respectively. The
value of 80 comes from an H44 compatibility field whose physical meaning
remains unverified. Both samples had the same root parts list and no
local TVOC or CO₂ server.

## Regression scope

These results predate the 9005 transition. The [9005 tests and coverage](#operating-profiles-on-the-five-purifiers)
cover the replacement of the profile selectors.

The sanitized host suite passed with 95.16% line coverage in the main
report. Both NVS groups (26 and 7 tests) ran without skips. The LLVM
coverage report retained a profile mismatch warning for the inline
`XiaomiHttp::diagnostic()`. The MJSTG1 model, watchdog, OTA and bench peer
scripts, the sanitized RVC MIoT and onboarding scripts, attestation check
and the four AutoCurve composition tests passed. Python tests passed for
RVC (58), the emulator harness (14), the CortexSim harness (11) and the
purifier fixtures (12 including the endpoint tests). The seven update cases in
`sim/cortexsim/run.sh` passed against the repository's existing controller
and simulator pins, using the host sender. None of these tests establishes
a live CASE session on hardware.

The signed MJSTG1 FULL image booted in esp-emu with both an unowned and a
saved synthetic identity. The MIoT control, OTA and statistics run passed
20 of 20 checks. It reported 66,924 bytes minimum internal heap and a
73,728-byte largest block at the last sample. The robot, MIoT, CHIP and
Wi-Fi tasks had at least 4,096, 3,680, 6,108 and 4,240 stack bytes spare,
respectively.

The signed purifier image passed both `sim.purifiers.run --packaged` and
`--curve` with the Python peer on each model. All five packaged boots
confirmed the second OTA slot. All ten runs checked Matter BLE and DNS-SD
discovery.

## Two firmware images on the simulated UART

[The firmware scenarios](../sim/cortexsim/test_cooperative.py) run the signed
purifier build in esp-emu with the controller from
[the cooperative pin](../sim/cooperative/mcu-revision.txt) on the ESP32
repository's [CortexSim pin](../cortexsim-revision.txt).
First run [the cooperative fixtures](../sim/cooperative/README.md) to
prepare the 3H slot and four other controller ELF files. Then use the
[emulator setup](../sim/cortexsim/README.md) with `MCU_ROOT` pointing to
a separate scratch checkout of [the original MCU pin](../mcu-revision.txt).
That checkout supplies the 3H stand-ins and Python flash packer. The tests
select the actual companion firmware from the cooperative fixtures.

```sh
for board in mb3 meb1 mb5 vb4 za1; do
    SCENARIO=cooperative sim/cortexsim/run-curve.sh "$board" build-matter
done
```

All six tests passed. Every model starts with active local curves and
zero revisions. Both revisions become positive after the ESP32 sends
the Auto and Sleep sets. The controller's readback matches both sets.
Each model refused generic LAN access to private reads and writes.

On the 3H, losing the first accepted 91:53 response led to a 91:58
readback. MCU power loss restored the default curves until the ESP32
resent both sets. An ESP32 reset left the controller's curves intact.
On a synthetic unit without bindings, the expected session numbers are
1, 2 and 3. Each opens disabled with transaction 1. The test inspects
the UART requests, response layout and LAN refusal codes. It does not
create a Matter fabric or inject readings.
