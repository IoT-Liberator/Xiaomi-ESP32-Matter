# Size and memory budget

This page records what the ESP32 application image may weigh, what it weighs, which
configuration and source changes brought it there, what each of them measured, and what a unit in
the field can still tell us. Every figure comes from the build workflow on the project's runners;
the run is named next to it. Nothing here was run on hardware.

## The budget

| Resource | Limit | Why |
|---|---:|---|
| Signed application image | 1,441,780 bytes | The application slot of the stock partition layout is 0x160000 = 1,441,792 bytes. A signed image is padded so that it ends 12 bytes before a 64 KiB boundary, so its size is always `n x 65,536 - 12`, and 1,441,780 (`n` = 22) is the largest size that fits |
| Static DRAM | 124,580 bytes | `.data`, `.bss` and `.noinit` of the application share this region with the first heap: every static byte is a byte less of heap. The region is 180,736 bytes in the linker script; 56,156 of them are reserved for the Bluetooth controller |
| Static IRAM | 131,072 bytes | Code that must run from RAM |

The signed size only moves in 64 KiB steps. Between two steps, the useful figure is the raw image
size (the sum of everything loaded: flash code, flash data, IRAM and initialised DRAM): the
verifier reports how many bytes the raw image can still grow before the signed image needs the
next step. The image file adds a few hundred bytes of headers and digest before padding, so that
margin is exact to within those bytes.

The 3H image (`MCU_MODEL=zhimi.airpurifier.mb3`: MIIO with the extensions of
[MIIO_EXTENSIONS.md](MIIO_EXTENSIONS.md), the MCU updater and the Auto curve endpoints) is held to
the same limits. Since 2026-12-06 it is the only image of the 3H ([DECISIONS.md](DECISIONS.md));
the default image of the sections below is the MIIO-only image, no longer built for the 3H. The
sections below are the record of how the images got there. Figures of the image built with an
earlier binary MCU link, which the MIIO extensions replaced, are not kept. The sections before
"One layout" were measured while an image could also be built for a partition table of this
project's own ([DECISIONS.md](DECISIONS.md)): their "Default" rows are images of that layout, and
their "Stock layout" row is what the default image is today.

## Result

| | `main` before (0.7.0) | This configuration | Change |
|---|---:|---:|---:|
| Default image, signed | 1,638,388 | 1,441,780 | -196,608 |
| Default image, raw | 1,606,977 | 1,387,889 | -219,088 |
| Default image, headroom to 1,441,780 (signed) | -196,608 (does not fit) | 0 (exactly the limit) | |
| Default image, raw growth left before the limit | none | 53,823 | |
| Default image, static DRAM | 118,188 (94.9 %) | 106,072 (85.1 %) | -12,116 |
| Default image, static IRAM | 121,459 (92.7 %) | 81,611 (62.3 %) | -39,848 |

Sources: `main` with only the reporting step added, run 46067834611 (default
image; that run printed the section table but not the tool's total, so the raw size given is the
sum of the table's flash code, flash data, IRAM and initialised DRAM; in the later runs the
tool's total is 4 bytes above that sum). This configuration:
run 46092732550; the commits after the one it built changed comments and documentation only.

The image is exactly at the largest signed size that fits the stock slot, so the signed
headroom is zero steps; the margin that exists is the raw growth in the table. The diagnostics
kept below are the reason: the error lines of the Matter stack measure 43,508 bytes, and without
them the raw image would be below 1,376,176 bytes, the largest raw size of the next lower step
(signed 1,376,244). See "Measured and left for a decision".

### Eight fabrics, the storage map and the stock-layout image

Later changes, measured the same way. The fabric limit went from five to eight
(`CONFIG_MAX_FABRICS=8`, `CONFIG_LWIP_IPV6_NUM_ADDRESSES=9`), every partition is now reached
through a storage map, and the same sources are also built for the manufacturer's partition
table (`STORAGE_LAYOUT=stock`, [STORAGE_MAP.md](STORAGE_MAP.md)). The stock-layout image is the
default, MIIO-only image with the stock storage map; it is held to the same limits and checks.

| Image | Figure | Five fabrics | Eight fabrics | Change |
|---|---|---:|---:|---:|
| Default | signed | 1,441,780 | 1,441,780 | 0 |
| | raw | 1,388,005 | 1,388,213 | +208 |
| | raw growth left before the limit | 53,707 | 53,499 | -208 |
| | static DRAM | 106,072 (85.1 %) | 115,856 (93.0 %) | +9,784 |
| | static IRAM | 81,611 | 81,611 | 0 |
| Stock layout | signed | 1,441,780 | 1,441,780 | 0 |
| | raw | 1,388,217 | 1,388,425 | +208 |
| | raw growth left before the limit | 53,495 | 53,287 | -208 |
| | static DRAM | 106,072 (85.1 %) | 115,856 (93.0 %) | +9,784 |
| | static IRAM | 81,611 | 81,611 | 0 |

Sources: five fabrics, run 46114890240; eight fabrics, run 46118504282. Both built all three
images; the second differs from the first in the two configuration lines (and in host-side
tools and one more required option of the stock fragment, which is the ESP-IDF default).

- **Eight fabrics cost static memory, not flash.** 9,784 bytes of static DRAM in every image
  (connectedhomeip's archive grows by 6,512 bytes, esp-matter's by 3,311, lwIP's by 188, all of
  it data sized from the fabric count: fabric table, 26 instead of 17 secure sessions, 24
  instead of 15 subscriptions with their path pools, read handlers, resumption cache, binding
  table) against about 210 bytes of code. That is 9,784 bytes less heap from the first heap
  region at run time. The default and stock-layout images have 8,724 bytes left under the static
  DRAM limit. What the smaller heap
  means while Matter, TLS and Bluetooth are active together can only be measured on a device.
- **The storage map costs 116 bytes** of the raw default image against
  the figures of the result table above, run 46096854090 on the commit this work started from,
  and no static DRAM or IRAM.
- **The stock-layout image is 212 bytes larger** than the default image: the lookup of the
  `coredump` partition and its initialisation by pointer. Static DRAM and IRAM are equal.
- Both images are still exactly at the largest signed size that fits the stock slot; the
  margin is the raw growth in the table.

Whether the flash can hold eight fabrics is a separate question from this build-time limit:
[STORAGE_MAP.md](STORAGE_MAP.md), "Sizing".

### Device records and the boot health check

Later changes again, measured the same way: on the stock layout the device records moved to a
range registered at start-up and the application confirms or gives up a new image itself
([STORAGE_MAP.md](STORAGE_MAP.md), [BOOT_HEALTH.md](BOOT_HEALTH.md)); a fabric is committed only
with room in Matter's storage; and the reply buffer of the MIIO engine is allocated once at
start-up instead of being static (decision record below).

| Image | Figure | Before | After | Change |
|---|---|---:|---:|---:|
| Default | signed | 1,441,780 | 1,441,780 | 0 |
| | raw | 1,388,213 | 1,388,509 | +296 |
| | raw growth left before the limit | 53,499 | 53,203 | -296 |
| | static DRAM | 115,856 | 115,856 | 0 |
| | static IRAM | 81,611 | 81,611 | 0 |
| Stock layout | signed | 1,441,780 | 1,441,780 | 0 |
| | raw | 1,388,425 | 1,392,073 | +3,648 |
| | raw growth left before the limit | 53,287 | 49,639 | -3,648 |
| | static DRAM | 115,856 | 115,896 | +40 |
| | static IRAM | 81,611 | 81,611 | 0 |

Sources: before, run 46118504282 (the eight-fabric column above); after, run 46136673391, which
built the three images at the last commit that changed firmware sources. The boot health check
with the image verification, the slot selection and the registered range cost 3,352 bytes of the
stock-layout image beyond what the storage guard and the interface cost every image.

#### Decision record: static DRAM (2026-11-28)

The owner asked for the candidates to be weighed on figures; the aim was 8,000 bytes left under
the static DRAM limit without removing a feature or a documented limit. "Counted" figures are
symbol sizes in a linker map of run 46122521213;
"A/B" is a dedicated build. Static DRAM and the first heap region share one memory region, so a
static byte that becomes a heap byte changes the limit's headroom and nothing else: the heap
column says what the unit really gains or loses.

| Candidate | Static DRAM | Heap | Risk | Decision |
|---|---:|---|---|---|
| Reply buffer of the MIIO engine (`tx_buf`, `main/miot_uart.c`), allocated once at start-up | -2,048 (counted) | +2,048 and an allocator header, for the life of the unit; allocated before any other traffic, so no fragmentation and no change of the peak | None in behaviour: the same buffer, the same size. Start-up fails cleanly if the allocation fails | **Applied**. Total RAM is unchanged: the unit has neither more nor less memory than before |
| Property cache of the UART engine in a compact layout (`MIOT_CACHE_MAX` = 64 entries of 136 bytes, 8,704 of the 14,748 bytes of `protocol`) | about -5,000 to -6,900 (counted from the structure: 12 bytes of key and time per entry and a shared text pool of 1 to 3 KB) | 0: a real saving | 64 values of 127 characters need 8,192 bytes wherever they are kept, so a smaller layout holds both documented limits only one at a time; when the pool is full a value is not cached and its readback is missing | Rejected here: it replaces two documented limits (`docs/MIOT_PROTOCOL.md`) by a joint one. The only candidate that saves memory rather than moving it; for the owner to decide |
| Removing one of the two staging buffers (write from the engine's buffer directly) | -2,048 | 0: a real saving | The copy exists so that the UART is written outside the lock; changing it changes the locking of the transmit path, which cannot be exercised without hardware | Rejected |
| connectedhomeip object pools on the heap (`CONFIG_CHIP_SYSTEM_CONFIG_POOL_USE_HEAP=y`) | **-25,744** (A/B, run 46136673391; raw image +260) | The pools are then allocated object by object when used: less than 25.7 KB while few sessions, subscriptions and exchanges are open, the same amount plus a header per object when the tables are full, and that peak falls in commissioning and in an update, when TLS, Bluetooth and the image buffers also want heap. Long-lived objects of different sizes interleave with short-lived ones: fragmentation, which cannot be measured without a device | High. The pools lose their upper bounds (the option's own help text warns of code that relies on them), so a peer that opens sessions or subscriptions is limited by the heap instead of by a table, and exhaustion shows as failed allocations anywhere in the firmware instead of a refused request | Rejected. The largest figure, and the one to revisit with heap measurements from a device |
| Matter event buffers (1,024 + 512 + 512 bytes, counted) | up to -2,048 | 0 | They are already at connectedhomeip's defaults; smaller buffers shorten the event history again | Rejected |
| NimBLE pools | 0 | They are heap already (`BT_NIMBLE_MEM_ALLOC_MODE_INTERNAL`): 12 x 256 and 24 x 320 bytes of message blocks, 30 x 70 of events. The Bluetooth statics are the controller's (4,380 + 2,048 bytes, counted), which no option of the host changes | Fewer blocks risk a stalled commissioning over Bluetooth; not testable here | Not changed |
| Task stacks | 0 (they are heap) | 8 to 12 KB each | No high-water marks exist; a stack is only reduced on a measurement from a device | Not changed |
| Group peer table (3,328, counted), access-control storage (2,048), scene handlers and colour control (about 5,000) | | 0 | The first two are capacities of the eight fabrics; the third cannot be removed without link errors ("Tried and rejected") | Not changed. The third has been removed since, with a patch of esp-matter: "Three unused clusters" |

Outcome: the default image has 8,724 bytes of static DRAM left and the stock-layout image
8,684. No feature and no documented limit changed. What the unit's heap looks
like with eight fabrics, TLS and Bluetooth active together is still unmeasured; the two
candidates that would change it (the cache layout and the object pools) are recorded with their
figures for that day.

The A/B build is repeatable: the build workflow takes an optional `ab_kconfig` input when it is
started by hand and then builds the 3H image once more with those Kconfig lines appended
(`SDKCONFIG_EXTRA` of `tools/build-firmware.sh`), reports its sizes and keeps its map in the
`size-evidence` artifact. Such a build is a measurement, not a deliverable.

### Factory data

The stock-layout image draws its own factory record, carries the common test attestation chain
and answers `matter.get_onboarding` ([FACTORY_DATA.md](FACTORY_DATA.md)). The other two images
gain the interface in front of the unchanged factory-data check and the dispatcher branch that
finds no payload to give.

| Image | Figure | Before | After | Change |
|---|---|---:|---:|---:|
| Default | signed | 1,441,780 | 1,441,780 | 0 |
| | raw | 1,392,241 | 1,392,577 | +336 |
| | raw growth left before the limit | 49,471 | 49,135 | -336 |
| | static DRAM | 116,088 | 116,088 | 0 |
| | static IRAM | 81,611 | 81,611 | 0 |
| Stock layout | signed | 1,441,780 | 1,441,780 | 0 |
| | raw | 1,395,789 | 1,402,865 | +7,076 |
| | raw growth left before the limit | 45,923 | 38,847 | -7,076 |
| | static DRAM | 116,128 | 116,136 | +8 |
| | static IRAM | 81,611 | 81,611 | 0 |

Sources: before, run 46157215455, the build of the tree this stage is based on, which includes
the gate in front of Matter's storage ([STORAGE_MAP.md](STORAGE_MAP.md)); that change is not
otherwise recorded in this document. After: run 46237122890, the build of this stage on that
tree. The same sources built before the gate existed (run 46151420070) grew by 7,020 bytes on the
stock layout and 324 on the other two; the breakdown below is from that run's linker map, and
the 56, 12 and 8 bytes more on the tree with the gate were not attributed.

Where 7,020 of the 7,076 bytes of the stock-layout image are, by object file in that linker map:

| Part | Bytes |
|---|---:|
| The record: draw, seal, copies, read-back (`factory_record.c`) | 2,275 |
| Glue to the stack: attestation provider, verifier call, checks, payload (`matter_factory_stock.cpp`) | 1,456 |
| The common attestation chain and key (`attestation_common_data.c`) | 1,294 |
| Onboarding payload encoders: QR text and manual code (`onboarding_payload.c`) | 901 |
| ESP-IDF's SAR ADC entropy source (`bootloader_random_esp32.c`), linked for the first time | 844 |
| The `matter.get_onboarding` branch of the dispatcher (`xiaomi_rpc.cpp`, 3,512 to 3,756) | 244 |
| The entropy bracket (`factory_entropy_stock.c`) | 152 |
| esp-matter's provider selection with a custom attestation provider (`esp_matter_providers.cpp`) | 118 |
| The factory-data check that moved out of `matter_runtime.cpp` | -500 |
| Not attributed: the stack's verifier generation, alignment | 236 |

The 8 bytes of static DRAM are the bracket's flag, the provider object (one pointer) and
esp-matter's pointer to it. The passcode is not kept in static memory. On the other two images
the 324 bytes of that run are the interface function with the unchanged check
(`matter_factory_project.cpp`
542 against 500 that left `matter_runtime.cpp`), the dispatcher branch (248) and alignment.

The payload encoders were written for this firmware instead of linking the stack's generator,
which is in no image; their cost is the 901 bytes above. What the stack's generator would have
cost was not measured.

### One layout

Since 2026-11-29 the image is built for the manufacturer's partition table alone
([DECISIONS.md](DECISIONS.md)), and the build workflow builds two images instead of three. The
default image is what the stock-layout image was; the other image is built for this layout for
the first time and now carries what only the stock-layout image carried: the factory record and
the common attestation chain, the boot health check and the registered device record range.

| Image | Figure | Before | After | Change |
|---|---|---:|---:|---:|
| Default (MIIO only) | signed | 1,441,780 | 1,441,780 | 0 |
| | raw | 1,402,865 | 1,402,793 | -72 |
| | raw growth left before the limit | 38,847 | 38,919 | +72 |
| | static DRAM | 116,136 (93.2 %) | 116,136 (93.2 %) | 0 |
| | static DRAM left under the limit | 8,444 | 8,444 | 0 |
| | static IRAM | 81,611 | 81,611 | 0 |

Sources: before, run 46243457461, the build of the tree this change started from: its
stock-layout image for the default rows. After: run 46250044482; the commits after the one it built changed
documentation and one comment of the partition table file only.

- The 72 bytes the default image lost were not attributed. Removed from it: the floor of a
  shared partition in the rule in front of Matter's storage, three functions of the storage map
  and one of the boot health interface.
- The default image is still exactly at the largest signed size that fits the slot.

### MCU images

The MCU image store, the download, the hand-over and the sender for the stock bootloader
([MCU_UPDATE.md](MCU_UPDATE.md), [DECISIONS.md](DECISIONS.md)) are linked only into the image
for this project's MCU firmware: the image for a stock MCU must contain none of it.

| Image | Figure | Before | After | Change |
|---|---|---:|---:|---:|
| Default (MIIO only) | signed | 1,441,780 | 1,441,780 | 0 |
| | raw | 1,402,793 | 1,402,801 | +8 |
| | raw growth left before the limit | 38,919 | 38,911 | -8 |
| | static DRAM | 116,136 (93.2 %) | 116,136 (93.2 %) | 0 |
| | static DRAM left under the limit | 8,444 | 8,444 | 0 |
| | static IRAM | 81,611 | 81,611 | 0 |

Sources: before, run 46254666709; after, run 46262818104; the commits after the one it built
changed tests and documentation only.

- Nothing of the feature is a static buffer: the job, the reader and the chunk are heap blocks
  for the time of one update (0.5 KB and 3.1 KB), and the task's stack is 8 KB of heap for the
  same time.
- **The default image** grew by 8 bytes raw and by no static DRAM: the dispatcher of the LAN
  requests reads the state of an update into two variables before it compares the method, and
  the three calls the storage map gained for `mimcu` are discarded by the linker where nothing
  calls them. Its map contains no symbol that starts with `stm32_update_`.
- The default image is still exactly at the largest signed size that fits the slot.

### Reachable before confirmed

A trial image is confirmed only when its owner can reach the unit
([BOOT_HEALTH.md](BOOT_HEALTH.md), [DECISIONS.md](DECISIONS.md)): the rule and its deadlines in
the boot health check, four queries of the Wi-Fi driver, the fabric count and the LAN service,
and a sixth field in `miIO.info`. Both images contain all of it.

| Image | Figure | Before | After | Change |
|---|---|---:|---:|---:|
| Default (MIIO only) | signed | 1,441,780 | 1,441,780 | 0 |
| | raw | 1,402,801 | 1,403,477 | +676 |
| | raw growth left before the limit | 38,911 | 38,235 | -676 |
| | static DRAM | 116,136 (93.2 %) | 116,144 (93.2 %) | +8 |
| | static DRAM left under the limit | 8,444 | 8,436 | -8 |
| | static IRAM | 81,611 | 81,611 | 0 |

Sources: before, run 46266968410; after, run 46279368069; the commit after the one it built
changed documentation only.

- The 8 bytes of static DRAM are the three flags the rule reads from other tasks (a fabric
  exists, the LAN service answered a request) and what the last second of a trial found
  missing; the seven words of the state are read-only data.
- The default image is still exactly at the largest signed size that fits the slot.

### MIIO actions

The MIIO dispatcher answers `action` for the two toggles and passes the write of `13:9` on
([MIIO_LAN.md](MIIO_LAN.md), [DECISIONS.md](DECISIONS.md), issue #19): one more handler in the
dispatcher beside the one for properties, the admission and the wait for the MCU's answer
shared between the two, and the two admitted actions as a comparison in the property map.

| Image | Figure | Before | After | Change |
|---|---|---:|---:|---:|
| Default (MIIO only) | signed | 1,441,780 | 1,441,780 | 0 |
| | raw | 1,403,477 | 1,404,153 | +676 |
| | raw growth left before the limit | 38,235 | 37,559 | -676 |
| | static DRAM | 116,144 (93.2 %) | 116,144 (93.2 %) | 0 |
| | static DRAM left under the limit | 8,436 | 8,436 | 0 |
| | static IRAM | 81,611 | 81,611 | 0 |

Sources: before, run 46279368069; after, run 46303400158; the commit after the one it built
changed documentation only.

- No static memory: the handler uses the admission record the property requests already had.
- Most of the growth is the handler's JSON reading, its answer and its messages; the accepted
  `13:9` write itself is one changed constant in the property table.
- The default image is still exactly at the largest signed size that fits the slot.

### Cloud event uploads

The MCU's event occurrences are uploaded to the Cloud session, and an upload that is not
acknowledged makes the next one wait longer ([XIAOMI_CLOUD.md](XIAOMI_CLOUD.md), "Reports and
events", [DECISIONS.md](DECISIONS.md), issue #21): a queue of four occurrences with its message
builder, the arbitration between occurrences and property batches, one receiver pointer in the
property map, and the doubling wait in the session.

| Image | Figure | Before | After | Change |
|---|---|---:|---:|---:|
| Default (MIIO only) | signed | 1,441,780 | 1,441,780 | 0 |
| | raw | 1,404,153 | 1,405,665 | +1,512 |
| | raw growth left before the limit | 37,559 | 36,047 | -1,512 |
| | static DRAM | 116,144 (93.2 %) | 116,152 (93.2 %) | +8 |
| | static DRAM left under the limit | 8,436 | 8,428 | -8 |
| | static IRAM | 81,611 | 81,611 | 0 |

Sources: before, run 46303400158; after, run 46314778643; the commit after the one it built
changed documentation only.

- The 8 bytes of static DRAM are the receiver of occurrences in the property map: a function
  pointer and its context. The queue itself, 448 bytes, is part of the Cloud client's object,
  which is allocated on the heap only on a unit where the Cloud client is enabled.
- The message of an occurrence is written with the formatter the image already has, without
  the JSON library and without an allocation; the property batches are built as before.
- The default image is still exactly at the largest signed size that fits the slot.

### Regions

One image serves five Cloud regions: the OTS host and the radio country are derived at run time
from the region of the unit's enrollment ([XIAOMI_CLOUD.md](XIAOMI_CLOUD.md), "Regions",
[DECISIONS.md](DECISIONS.md), issue #23). Added: the table of regions, the lookup in it, the host
built per connection, the optional `region` key read from the enrollment record, the radio
country given to the driver with a configuration, and two diagnostics in place of one.

| Image | Figure | Before | After | Change |
|---|---|---:|---:|---:|
| Default (MIIO only) | signed | 1,441,780 | 1,441,780 | 0 |
| | raw | 1,405,665 | 1,406,073 | +408 |
| | raw growth left before the limit | 36,047 | 35,639 | -408 |
| | static DRAM | 116,152 (93.2 %) | 116,152 (93.2 %) | 0 |
| | static DRAM left under the limit | 8,428 | 8,428 | 0 |
| | static IRAM | 81,611 | 81,611 | 0 |

Sources: before, run 46314778643; after, run 46324318546; the commit after the one it built
changed documentation only.

- No static memory: the table (20 bytes) and the host suffix are constants in flash, and the
  host of a connection (17 bytes) is on the stack of the Cloud client's task.
- The default image is still exactly at the largest signed size that fits the slot.

### Three safe levers

The three levers the size study classes as safe ([BLE_SIZE_STUDY.md](BLE_SIZE_STUDY.md)),
applied together: the directory functions of the VFS, the reading of elliptic-curve keys with
explicit parameters, and the parts of the NimBLE host nothing registers or calls. The study
built each of them alone, on the image for this project's MCU firmware of that time; this is the
first build of all three, and of the default image with any of them. What each option removes and who was searched for a user of it
is in [DECISIONS.md](DECISIONS.md), "three configuration levers that nothing depends on".

| Image | Figure | Before | After | Change |
|---|---|---:|---:|---:|
| Default (MIIO only) | signed | 1,441,780 | 1,441,780 | 0 |
| | raw | 1,406,073 | 1,403,961 | -2,112 |
| | raw growth left before the limit | 35,639 | 37,751 | +2,112 |
| | static DRAM | 116,152 (93.2 %) | 116,096 (93.2 %) | -56 |
| | static DRAM left under the limit | 8,428 | 8,484 | +56 |
| | static IRAM | 81,611 | 81,611 | 0 |

Sources: before, run 46395871317, `main`; after, run 46512698120;
the commits after the one it built changed documentation only.

Where the bytes are, by object file, as the difference of the two linker maps:

| Lever | Default | The study, alone |
|---|---:|---:|
| `VFS_SUPPORT_DIR=n`: `vfs.c` 691, the UART device 155, the null device 132, the console 86, the socket registration 5 | -1,069 | -1,120 |
| `MBEDTLS_PK_PARSE_EC_EXTENDED=n`: `pkparse.c` and the list of curves in `ecp.c`, 56 bytes of it static DRAM | -855 | -808 flash, -56 static DRAM |
| NimBLE: `ble_gap.c` 155 and `ble_hs_hci_evt.c` 94, all of it the direct test mode | -249 | -248 |
| Not attributed: literals and alignment in other object files | 5 | |
| **Raw image** (static DRAM that is not initialised is not part of it) | **-2,112** | about -2,180 as a sum |

- **The sum held.** 2,112 bytes on the default image, which the study did not build, against
  the 2,176 the three separate builds add up to. Static DRAM falls by 56 bytes, IRAM by none.
- **Two of the options do nothing here.** `MBEDTLS_FS_IO` goes off with `VFS_SUPPORT_DIR`,
  which it depends on, and no file function of mbedTLS was in the image to begin with: the
  study's "directory functions" build had already lost the option, and its 1,120 bytes are the
  VFS alone. `MBEDTLS_PK_PARSE_EC_COMPRESSED` guards a path of the PSA key representation that
  this configuration does not compile; compressed points are read as before.
- **The NimBLE lever is the test mode.** Of its sixteen options, the twelve services, the extra
  advertising fields, the signed-write counter and the host status query were already dropped
  by the linker; the 249 bytes are the three test events, which the host's event table kept.
- The default image has 37,751 bytes of raw growth left before the signed image no longer fits
  the slot, and 8,484 bytes of static DRAM under the limit.
- The default image is still exactly at the largest signed size that fits the slot.

### Three unused clusters

The implementations of Level Control, Scenes Management and Colour Control are no longer
linked. No endpoint has these clusters; why they were in the image all the same, how they were
taken out and why nothing a controller can see changes is in [DECISIONS.md](DECISIONS.md),
"Level Control, Scenes Management and Colour Control are not built". The size study had
estimated them from the linker map at about 22,800 bytes of flash and 6,300 of static DRAM.

| Image | Figure | Before | After | Change |
|---|---|---:|---:|---:|
| Default (MIIO only) | signed | 1,441,780 | 1,441,780 | 0 |
| | raw | 1,403,961 | 1,379,465 | -24,496 |
| | raw growth left before the limit | 37,751 | 62,247 | +24,496 |
| | static DRAM | 116,096 (93.2 %) | 109,824 (88.2 %) | -6,272 |
| | static DRAM left under the limit | 8,484 | 14,756 | +6,272 |
| | static IRAM | 81,611 | 81,611 | 0 |

Sources: before, run 46512698120, the build of "Three safe levers"; after, run 46514961532; the
commits after the one it built changed documentation only.

Where the bytes are, by object file, as the difference of the two linker maps
(code, constants and static memory together):

| Part | Default | Of it static DRAM |
|---|---:|---:|
| The Colour Control server (`color-control-server.cpp`) | -9,698 | 2,580 |
| The scene table, the handler base, the validator of scene values and the extension field sets | -9,427 | 44 |
| The scene handlers of the On/Off and Mode Select servers, which the purifier uses | -4,378 | 2,128 |
| The legacy Level Control server and the On/Off server's call into it | -4,356 | 1,464 |
| The attribute accessors and decoders of the two clusters | -2,047 | 0 |
| esp-matter's scenes server | -993 | 57 |
| Other object files: shared inline functions that are now emitted elsewhere, literals | +351 | 0 |
| **Sum** | **-30,548** | **6,273** |

- **24,496 bytes of the default image**, against an estimate of 22,800, and no IRAM. The raw image does not contain static memory that is not initialised,
  which is all but 4 bytes of the 6,273; the 220 bytes or so that then remain between the sum
  and the raw figure are alignment.
- **6,272 bytes of static DRAM** become heap from the first heap region: the
  state of the Colour Control server (1,584) and four scene handlers of about 1,000 bytes each,
  two of them in servers the purifier uses, and the Level Control state table (480). Static
  DRAM is at 88.2 % of its limit instead of 93.2 %, with 14,756 bytes left under it.
- The default image has 62,247 bytes of raw growth left before the signed image no longer fits
  the slot.
- The default image is still exactly at the largest signed size that fits the slot. It is now
  3,289 bytes of raw size above the next lower 64 KiB step (1,376,176).
- `tools/matter_clusters.py`, run by the verifier on every image, reads from the linker map
  which clusters and device types the image can instantiate and compares them with the
  product's list (29 clusters, 7 device types), and requires that the object files of the
  three implementations contribute no byte. On the maps of the image before it reports those
  object files, 25,611 bytes of them in the default image, and no difference in clusters or
  device types.

### Profile endpoints in the 3H image

Endpoints 6 to 12 of the Auto curve profiles ([AUTO_CURVE.md](AUTO_CURVE.md)) are in the 3H image
only. Most of their cost is Scenes Management (its server, scene table, scene handlers and the
attribute value pairs of its storage), which On/Off Plug-in Unit requires in Matter 1.6. To fit,
the 3H image compiles no log line of connectedhomeip (`CHIP_LOG_DEFAULT_LEVEL_NONE`,
`tools/product_catalog.py`): the lever "No error lines from connectedhomeip" of "Measured and
left for a decision", applied on the owner's decision of 2026-12-05
([DECISIONS.md](DECISIONS.md)). The owner first chose the ten unused elliptic curves of mbedTLS,
which were not enough for the slices still to come, and then replaced it with this one; the
curves stay in. The default image keeps its error lines. The figures measured for this section
were of the image built with the earlier binary MCU link and are not kept.

### ESP-IDF 6

Moving the pinned pair from ESP-IDF v5.5.5 with esp-matter release/v1.6 to ESP-IDF v6.0.3 with
esp-matter release/v1.6.1 ([SDK_INTEGRATION.md](SDK_INTEGRATION.md)), built locally:

| Figure | ESP-IDF 5 | ESP-IDF 6 as configured before | ESP-IDF 6 with the trims below |
|---|---:|---:|---:|
| default image, raw | 1,384,005 | 1,407,701 | 1,404,365 |
| default image, raw growth left before the limit | 57,707 | 34,011 | 37,347 |
| default image, static DRAM | not measured | not measured | 108,572 (87.2 %) |

Most of the growth is cryptography: ESP-IDF 6 carries mbedTLS 4, whose PSA core (`libtfpsacrypto`,
115,976 bytes in the archive table) replaces the two libraries of mbedTLS 3 (94,658 together), and
links the finite-field Diffie-Hellman groups of RFC 7919, which no option of ESP-IDF turns off.
The trims are the ones no peer can see: the CFB, OFB and XTS block-cipher modes, which no TLS
suite, Matter or Wi-Fi uses, the self-test code and deterministic ECDSA (a signature made with a
random nonce verifies the same way), together -3,296 bytes. The curves, hashes and RSA stay: they
are offered in the Cloud client's ClientHello. newlib with the size-reduced formatter instead of
picolibc, the C library ESP-IDF 6 chooses, measured +8,956 bytes in the default image and was not
kept.

### Registration and login on the vendor's Bluetooth LE side (issue #16)

With registration and login ([XIAOMI_BLE.md](XIAOMI_BLE.md), "Registration and login"), the five
characteristics of the stock service and the stock advertisement, the 3H image with
`CONFIG_XIAOMI_BLE` (built by CI, never published) is raw 1,441,549 bytes, **163 bytes before
the limit**: +2,600 bytes and +152 bytes of static DRAM (113,172) over the same image without
them. The option stays off in the deliverables, which do not change. The first build was a few
hundred bytes over; what brought it under was smaller code in the feature itself (no
wipes of buffers that hold nothing secret, a flag instead of a sequence lock for the
enrollment's token), nothing a peer can see. The provisioning frames of issue #17 did not fit
beside it without a trim elsewhere in the image: "Xiaomi BLE provisioning".

### Xiaomi BLE provisioning (issue #17)

The 3H image leaves out ESP-IDF's table of error names (`CONFIG_ESP_ERR_TO_NAME_LOOKUP=n`, set by
`tools/product_catalog.py` for the image with the MIIO extensions): with `CONFIG_XIAOMI_BLE` and #16, raw
1,434,041 bytes, 7,671 before the limit. The Wi-Fi set-up over Bluetooth LE
([XIAOMI_BLE.md](XIAOMI_BLE.md), "Wi-Fi provisioning"; the Xiaomi transaction of the Wi-Fi
broker) then costs 1,952 bytes: raw 1,435,993, **5,719 bytes before the limit**. The price is
that an error line of the Matter ESP32 platform layer or of ESP-IDF shows the error's number
instead of its name ("Tried and rejected" describes the earlier measurement). The image without
`CONFIG_XIAOMI_BLE` gains the same table.

### The vendor's Bluetooth LE side, as an option

`CONFIG_XIAOMI_BLE` ([XIAOMI_BLE.md](XIAOMI_BLE.md); [DECISIONS.md](DECISIONS.md), 2026-12-01) is
off, and the two images this repository delivers are byte for byte the size they were under
"Three unused clusters": the option adds no line to the configuration header and no source to
the build while it is off. The build workflow builds both images a second time with the option
on, verifies them like the deliverables and keeps their evidence in the `size-evidence`
artifact. The product number of the advertisement is 0 in those builds, as in
any build until the owner sets it; the code that builds and sends the advertisement is linked
all the same, because the refusal is made at run time.

| Image | Figure | Without the option | With the option | Cost |
|---|---|---:|---:|---:|
| Default (MIIO only) | signed | 1,441,780 | 1,441,780 | 0 |
|  | raw | 1,379,465 | 1,383,805 | +4,340 |
|  | raw growth left before the limit | 62,247 | 57,907 | -4,340 |
|  | static DRAM | 109,824 | 110,296 | +472 |
|  | static DRAM left under the limit | 14,756 | 14,284 | -472 |
|  | static IRAM | 81,611 | 81,611 | 0 |

Sources: run 46561502954, all four builds in one run; the commits after the one it
built changed documentation only. The two builds without the option equal run 46514961532 in
raw size, static DRAM and IRAM.

Where the bytes are, by object file, as the difference of the linker maps with and without the
option (code, constants and static memory together):

| Part | Default | Of it static DRAM |
|---|---:|---:|
| The coordinator (`ble_coordinator.c`) | 2,878 | 379 |
| The connection router and the session (`ble_router.c`) | 892 | 0 |
| The rule (`ble_adv_arbiter.c`) | 378 | 0 |
| The advertisement (`xiaomi_beacon.c`) | 254 | 0 |
| Lock, clock and timer (`ble_coordinator_port.c`) | 287 | 92 |
| The call from the enrollment (`xiaomi_enrollment.cpp`) | 7 | 0 |
| Other object files: `ble_hs_synced`, linked for the first time (22), and literals and alignment that moved elsewhere | +61 | |
| **Sum** | **4,757** | **471** |

- **4,340 bytes of the default image, 472 bytes of static DRAM and no IRAM.** The size study
  measured a skeleton of this kind, with stub handlers and no rule, at 2,216 bytes and 352 bytes of static DRAM, and estimated the coordinator and
  the routing of issues #14 and #15 at 3,000 to 5,000 bytes more
  ([BLE_SIZE_STUDY.md](BLE_SIZE_STUDY.md)). What is built here has the rule, the guard in front
  of Matter's service and the session, and no framing, authentication or provisioning.
- The raw image does not contain static memory that is not initialised, which is all of the
  471 bytes: the sum without them is 4,286 bytes, and the 54 bytes that remain to the raw figure
  are alignment. The static DRAM figure of the size tool is 472, one byte of padding
  more than the two object files.
- With the option, the default image has 57,907 bytes of raw growth left before the signed
  image no longer fits the slot, and 14,284 bytes of static DRAM under the limit. It is still at
  the largest signed size that fits the slot.
- The static memory is the coordinator's state (Matter's advertisement and scan response as it
  gave them, 31 bytes each, its parameters and handler, the table of three connections and the
  session), the copy of Matter's service definition behind the guard, and the lock. Nothing is
  allocated after start-up: the lock is static, and the one allocation is NimBLE's own for the
  timer, made once when Matter registers its service.
- Not measured, because only a unit shows it: the heap. NimBLE's attribute table grows by the
  vendor's service: nine attributes, two of them subscription descriptors, whose state NimBLE
  keeps per connection.
- No NimBLE option turned off under "Three safe levers" is turned on again, and the security
  manager stays out (25,164 bytes in the size study).

### Onboarding reset and the other slot

`matter.reset_onboarding` and `boot.select_other` ([MIIO_LAN.md](MIIO_LAN.md), issues #39 and
#40) add:

- two handlers in the dispatcher;
- the renewal of the factory record, which reuses the draw, the write and the read-back the
  first record already had;
- the closing of a commissioning window;
- the reading of the other slot's descriptor and a call of the existing otadata plan.

| Image | Figure | Before | After | Change |
|---|---|---:|---:|---:|
| Default (MIIO only) | signed | 1,441,780 | 1,441,780 | 0 |
| | raw | 1,379,465 | 1,381,709 | +2,244 |
| | raw growth left before the limit | 62,247 | 60,003 | -2,244 |
| | static DRAM | 109,824 (88.2 %) | 109,824 (88.2 %) | 0 |
| | static DRAM left under the limit | 14,756 | 14,756 | 0 |
| | static IRAM | 81,611 | 81,611 | 0 |

Sources: before, run 46843964914 (`main`). After, run 46852226013. The commit
after the one it built changed documentation only.

- No static memory is added: the new state is on the stack of the request or in NVS.
- During a renewal the device records hold 9 more NVS entries (73 in all), within the margin of
  [STORAGE_MAP.md](STORAGE_MAP.md).

### How connectedhomeip is compiled

The connectedhomeip static library is built by its own GN build with `is_debug = true`, which adds
`-Og` to the common flags. The flags of the ESP-IDF build, which contain `-Os`, follow in the
language-specific flag group, and the compile rules put that group last
(`... ${cflags} ${cflags_cc} ...`), so `-Os` is the effective level for all 752 GN targets.
Evidence: `chip-build-flags.txt` in the `size-evidence` artifact of every build (first seen in run
46067834611). The library was already size-optimised; nothing was changed here.

### Silent panic (2026-12-08)

The fixes of the review of pull request #113 took the 3H image with `CONFIG_XIAOMI_BLE` 228 bytes past
the slot limit (it had 163 bytes left before them; one CRC-32C loop and a compact table of
EEPROM words gave back 80). The owner chose the silent panic ([DECISIONS.md](DECISIONS.md),
2026-12-08), measured earlier at -1,844 bytes and rejected then for the register dump and
backtrace it removes. A panic now restarts the unit at once and prints nothing on UART0.

| Image | Figure | Before | After | Change |
|---|---|---:|---:|---:|
| 3H with `CONFIG_XIAOMI_BLE` | raw | 1,441,940 | 1,439,921 | -2,019 |
|  | raw growth left before the limit | -228 | 1,791 | +2,019 |

Both figures include the 80 bytes of the CRC and the table. Measured on local builds with this option; static DRAM and IRAM of the 3H image are 112,572 and 82,359 bytes.

## Levers applied

Method column:

- "archive" is the change of that archive between the `main` baseline run 46067834611 and run
  46077040205, an earlier state of this branch: this configuration with every component still
  logging errors and without the error-name table. It is a measurement, but an archive is shared
  by several levers where the row says so.
- "study" is a dedicated build of the image for this project's MCU firmware of that time with
  that lever alone, against the reference build of the same run (run 46334486521,
  [BLE_SIZE_STUDY.md](BLE_SIZE_STUDY.md)); what the three measure together on the default image
  is under "Three safe levers".
- "A/B" is a dedicated build of the default image that differs from run 46077040205 in that lever
  only (run 46081367247). A variant is a Kconfig fragment appended to the generated `sdkconfig`
  after `sdkconfig.defaults`; one of the nine builds of that run repeated the reference
  configuration and reproduced its three figures exactly.

Flash figures are bytes of the raw image; negative is smaller. The final configuration (run
46092732550) differs from run 46077040205 only in the third row and in the error-name table.

| Lever | Options or code | Flash | Static DRAM | IRAM | Method |
|---|---|---:|---:|---:|---|
| Size-reduced printf/scanf | `LIBC_NEWLIB_NANO_FORMAT=y`, after `main/decimal64.h` replaced the five `ll` conversions | -30,472 | 0 | 0 | archive (`libc.a`, `libm.a` replaced by `libc_nano.a`, `libm_nano.a`) |
| Log level warning to error, no tag table, silent assertions and checks | `LOG_DEFAULT_LEVEL_ERROR`, `LOG_TAG_LEVEL_IMPL_NONE`, `LOG_DYNAMIC_LEVEL_CONTROL=n`, `COMPILER_OPTIMIZATION_ASSERTIONS_SILENT`, `COMPILER_OPTIMIZATION_CHECKS_SILENT` | about -54,000 in the merged string pool, plus part of most archives below | -3,093 (`libhal.a` -2,821, `liblog.a` -272) | -134 | archive, not isolated from the rows that share an archive |
| ESP-IDF components compiled without log statements | `LOG_LOCAL_LEVEL=0` for every ESP-IDF component except `esp_system` and `esp-tls` (`CMakeLists.txt`) | -20,752 for all components; keeping `esp_system`, `esp-tls` and the error-name table gives back 12,576, so the net effect is -8,176 | -668 | -356 | A/B for all components; the give-back is the difference between that A/B build and run 46092732550, not split further |
| Wi-Fi features nobody uses | `ESP_WIFI_ENABLE_SAE_PK=n`, `ESP_WIFI_ENABLE_WPA3_OWE_STA=n`, `ESP_WIFI_ENTERPRISE_SUPPORT=n` | -6,637 | -40 | 0 | archive (`libwpa_supplicant.a`; shared with the log level) |
| Wi-Fi code out of IRAM | `ESP_WIFI_IRAM_OPT=n`, `ESP_WIFI_RX_IRAM_OPT=n` | 0 (the code moves to flash) | 0 | -25,086 | archive (`libpp.a` -19,786, `libnet80211.a` -5,300) |
| FreeRTOS and ring buffer code out of IRAM | `FREERTOS_PLACE_FUNCTIONS_INTO_FLASH=y`, `RINGBUF_PLACE_FUNCTIONS_INTO_FLASH=y` | 0 | 0 | -11,567 | archive (`libfreertos.a` -9,666, `libesp_ringbuf.a` -1,901) |
| Bluetooth LE peripheral only, no security manager | `BT_NIMBLE_ROLE_CENTRAL=n`, `BT_NIMBLE_ROLE_OBSERVER=n`, `BT_NIMBLE_SECURITY_ENABLE=n`, `BT_NIMBLE_PRINT_ERR_NAME=n`, `BT_NIMBLE_LOG_LEVEL_ERROR` | -46,449, of which the security manager is 24,972 | -21 | -84 | archive (`libbt.a`); A/B for the security manager |
| mbedTLS without the TLS server role, unused key exchanges and tables | `MBEDTLS_TLS_CLIENT_ONLY`, `MBEDTLS_KEY_EXCHANGE_RSA=n`, `_ECDHE_RSA=n`, `_ECDH_ECDSA=n`, `_ECDH_RSA=n`, `MBEDTLS_SSL_RENEGOTIATION=n`, `MBEDTLS_SSL_ALPN=n`, `MBEDTLS_ERROR_STRINGS=n`, `MBEDTLS_PEM_WRITE_C=n`, `MBEDTLS_X509_CRL_PARSE_C=n`, `MBEDTLS_X509_CSR_PARSE_C=n`, `MBEDTLS_CERTIFICATE_BUNDLE=n`, `MBEDTLS_GCM_SUPPORT_NON_AES_CIPHER=n` (since turned back on: it broke AES-CCM, see `sdkconfig.defaults`) | -16,828 | -176 | 0 | archive (`libmbedtls.a` -8,576, `libmbedcrypto.a` -7,939, `libmbedx509.a` -313) |
| No DHCP server | `LWIP_DHCPS=n` | -15,108 | 0 | 0 | archive (`liblwip.a`; shared with the assertion strings of lwIP) |
| No termios | `VFS_SUPPORT_TERMIOS=n` | -553 | 0 | 0 | archive (`libvfs.a`) |
| No directory functions in the VFS, and with them no file functions in mbedTLS | `VFS_SUPPORT_DIR=n`; `MBEDTLS_FS_IO` depends on it and is held off by `tools/verify-firmware.py` | -1,120 | 0 | 0 | study |
| No elliptic-curve keys with explicit parameters | `MBEDTLS_PK_PARSE_EC_EXTENDED=n`, `MBEDTLS_PK_PARSE_EC_COMPRESSED=n` | -808 | -56 | 0 | study |
| NimBLE without its ready-made services, test mode and unused procedures | twelve `BT_NIMBLE_*_SERVICE=n`, `BT_NIMBLE_DTM_MODE_TEST=n`, `BT_NIMBLE_EXTRA_ADV_FIELDS=n`, `BT_NIMBLE_SM_SIGN_CNT=n`, `BT_NIMBLE_CHK_HOST_STATUS=n` | -248 | 0 | 0 | study |
| Level Control, Scenes Management and Colour Control not built | `SUPPORT_LEVEL_CONTROL_CLUSTER=n`, `SUPPORT_SCENES_CLUSTER=n`, `SUPPORT_COLOR_CONTROL_CLUSTER=n`, with `tools/sdk-patches/unused-clusters.patch` | -24,496 | -6,272 | 0 | before and after on the default image, "Three unused clusters" |
| Twenty Matter clusters not compiled, smaller Matter event buffers | 20 `SUPPORT_*_CLUSTER=n` lines, `EVENT_LOGGING_CRIT_BUFFER_SIZE=1024`, `EVENT_LOGGING_INFO_BUFFER_SIZE=512`, `EVENT_LOGGING_DEBUG_BUFFER_SIZE=512` | -16,646 | -4,096 (the three buffers) | 0 | archive (`libesp_matter.a`; shared with the log level) |
| Queued UART requests stored compactly | `miot_queued_t` in `main/miot_protocol.[ch]` | -3,672 with the other changes in `libmain.a` | -4,320 | 0 | archive, and the `protocol` symbol in the linker map: 19,068 to 14,748 bytes |
| connectedhomeip log filtering and message pretty-printing off | `CHIP_LOG_FILTERING=n`, `CHIP_CONFIG_IM_PRETTY_PRINT=n` | no reduction (`libCHIP.a` +1,325) | 0 | 0 | archive |

Between the baseline and run 46077040205 the raw image shrank by 210,912 bytes, static DRAM by
11,448 and IRAM by 39,492; the third row then took the totals to the figures of the result table.

## Tried and rejected

| Lever | Result | Reason |
|---|---|---|
| Short connectedhomeip error text (`CHIP_CONFIG_SHORT_ERROR_STR`) through a project configuration header | Nothing to gain | It is already on. The GN build sets it for every embedded target (`chip_target_style == "embedded"` in `src/lib/core/BUILD.gn`); the generated build configuration defines it before a project header is read |
| `SUPPORT_OTA_SOFTWARE_UPDATE_PROVIDER_CLUSTER=n` | Link error (run 46074070826) | Endpoint 0 carries the client side of that cluster, and esp-matter's data model then references the server class |
| `SUPPORT_LEVEL_CONTROL_CLUSTER=n`, `SUPPORT_SCENES_CLUSTER=n`, `SUPPORT_COLOR_CONTROL_CLUSTER=n` by configuration alone | Link error (A/B) | esp-matter compiles the level control glue unconditionally and defines the plugin macros for all three; the glue references the colour control callback. Applied since, with a patch that makes esp-matter follow the three options: "Three unused clusters" |
| `ESP_ERR_TO_NAME_LOOKUP=n` | Built, about -7.9 KB (the name table and its strings in the baseline map) | At least fifteen error lines of the Matter ESP32 platform layer print the cause only as that name; without the table they print `UNKNOWN ERROR`. The option was in the first measured configuration and went back to its default; since issue #17 the 3H image leaves the table out ("Xiaomi BLE provisioning") |
| Core dump to flash (`ESP_COREDUMP_ENABLE_TO_FLASH`, ELF format, CRC32) | +12,092 bytes, static DRAM +1,472, IRAM +52 (A/B) | No existing path reads the dump remotely (the Diagnostic Logs cluster is not part of the product), so it would only help a unit that is opened and read out over serial. It has no place to go either: the `coredump` partition is Matter's storage ([STORAGE_MAP.md](STORAGE_MAP.md)), and the verifier rejects the option |
| Compact reset-reason and PC record in RTC memory | Not built | It needs new code in the panic path, which cannot be exercised without hardware. `BootReason` and `RebootCount` of General Diagnostics already give the remote sign of a crash |

## Measured and left for a decision

| Lever | Measured (A/B, default image) | Why it is not applied |
|---|---|---|
| No error lines from connectedhomeip (`CHIP_LOG_DEFAULT_LEVEL_NONE`) | -43,508 bytes | Deliberately kept in the default image: they are the error reporting of the Matter stack. Applied to the 3H image since 2026-12-05 ("Profile endpoints in the 3H image") |
| No log lines at all (`LOG_DEFAULT_LEVEL_NONE`) | -83,960 bytes, static DRAM -704, IRAM -424 | A silent device |
| Ten unused elliptic curves and client session tickets out of mbedTLS | -7,376 bytes, static DRAM -40 | Both are visible in the TLS ClientHello of the Xiaomi cloud client (supported groups, session ticket extension). The handshake cannot be tried without opening a cloud session |
| Bluetooth security manager back in (`BT_NIMBLE_SECURITY_ENABLE=y`) | +24,972 bytes, static DRAM +16 | Not needed by Matter commissioning. This is the price if the planned Xiaomi GATT service turns out to need link-layer pairing; `docs/XIAOMI_BLE_WIFI_PLAN.md` lists no such requirement |

## Not tried

- **The 64-entry property cache of the UART engine** (8,704 bytes, the largest static object of
  the application after this change). `docs/MIOT_PROTOCOL.md` documents 64 entries and values of
  up to 127 characters, and no smaller layout holds 64 such values. A layout with short values
  inline and a small pool for long ones would save about 5 KB and add a new joint limit; that is a
  change of a documented limit and is left to the owner.
- **Task stack sizes** (`miot_ascii` and `miio_lan` 12,288 bytes, `xiaomi_ots`, `xiaomi_rpc`,
  `miio_ota`, main and CHIP 8,192). The build's stack-usage data lists the largest frames
  (`dispatch` 2,896, `XiaomiHttp::open` 2,560, `miio_decode` 2,128, `miio_encode` 2,112,
  `mcu_link_snapshot` 1,808, `enqueue_request` 1,648 bytes) but not the depth of the SDK calls
  below them. A stack is only reduced on measured high-water marks from a device.
- **connectedhomeip object pools on the heap** (`CHIP_SYSTEM_CONFIG_POOL_USE_HEAP`). Measured
  since (25,744 bytes of static DRAM) and rejected: see the decision record above.
- **Persistent subscriptions and the test event trigger** off. Both change Matter behaviour.
- **IPv4/IPv6 fragmentation, loopback interface, out-of-order TCP segments** off in lwIP.
  Behaviour under packet loss and large messages cannot be judged without a device.
- **Heap and libc lock functions out of IRAM, IRAM as 8-bit heap, `SRAM1` as IRAM.** Unsafe or
  unsupported with the stock bootloader; IRAM is no longer scarce.
- **The cloud root certificate as DER instead of PEM**, a hand-written JSON codec instead of
  cJSON, a fixed-point number parser instead of `strtod`. Source rewrites of network-facing
  parsers, out of scope for a configuration change.
- **NimBLE buffer pool counts, Wi-Fi buffer counts, mbedTLS dynamic buffers, TLS record size.**
  They change heap use, not the image or static memory, and need a device to verify.
- **Product variants** (no cloud, no LAN, no electrical measurement, no binding client).

## What behaves differently from `main`

- UART0 carries error lines only, and only those listed under "Diagnostics that remain".
- A controller that reads Matter events after the fact finds a shorter history.
- The Wi-Fi receive and transmit paths, FreeRTOS calls outside interrupts and ring buffer calls
  run from flash instead of RAM. Peak Wi-Fi throughput is lower; ESP-IDF documents both Wi-Fi
  options as speed optimisations only. Code that has to run while the flash cache is off
  (interrupt-context FreeRTOS and ring buffer functions, the flash driver) stays in RAM.
- Wi-Fi no longer offers SAE-PK, opportunistic wireless encryption or enterprise (802.1X)
  authentication. WPA2-PSK, WPA3-SAE with hash-to-element and protected management frames stay.
- Bluetooth LE can no longer scan, initiate a connection, pair or bond. Matter commissioning needs
  none of these.
- The log level can no longer be changed at run time (`esp_log_level_set()` has no effect), and
  connectedhomeip's log category filter is not compiled.
- The UART engine no longer echoes, in the completion callback, a value that was passed with a GET
  or ACTION request. Such a value was never sent, and no caller passed one.
- The On/Off and Mode Select servers keep no scene handlers, and the On/Off server does not look
  for a Level Control cluster to move with it. No endpoint has a Scenes Management or a Level
  Control cluster, so no controller could reach either ("Three unused clusters").
- An elliptic-curve key or certificate whose curve is written out as explicit parameters is no
  longer read; a named curve is, with a compressed or an uncompressed point. The functions of
  the C library that work on a file name or a directory answer "not implemented"; no file system
  was ever mounted for them to work on.

- Up to eight fabrics can be commissioned instead of five, and 9,784 bytes of the first heap
  region are static tables instead of heap ("Eight fabrics, the storage map and the stock-layout
  image").

Nothing else is intended to differ: UART, LAN and cloud wire formats, the TLS ClientHello of the
cloud client, the partition table, the bootloader and the signing configuration are unchanged.

## Diagnostics that remain

Nothing below needs new code. Everything on UART0 needs physical access to the module's console
pins (115200 baud); the Matter attributes can be read by any commissioned controller.

| Source | What a unit still reports | What changed against 0.7.0 on `main` |
|---|---|---|
| Boot ROM and bootloader, UART0 | Reset cause and boot mode line of the ROM; the bootloader's own log | Nothing: the bootloader configuration is untouched |
| Panic handler, UART0 | Nothing since 2026-12-08: a panic, a failed `assert` or `ESP_ERROR_CHECK` restarts the unit without a report ("Silent panic") | Before that date the `Guru Meditation Error` with cause, register dump and backtrace, or `abort() was called at PC 0x...` with backtrace, was printed before the reboot. The reboot is seen through `BootReason` and `RebootCount` (below) |
| Application error lines, UART0 | Every `ESP_LOGE` of `main/` and `components/time_sntp`: UART1 start failure, Matter start failure, missing or invalid factory data, OTA start-up check failure and rollback, UART data loss, attribute report failures, temperature and humidity report rejection, broker storage uncertainty and broker diagnostics, rejected OTA candidate identity | Warning and information lines are no longer compiled: `Identify requested`, `Snapshot not queued`, the SNTP progress lines, the cloud session state lines, MCU event and request traces |
| connectedhomeip and esp-matter error lines, UART0 | Every error-level line of the Matter stack. An error is printed as its code, for example `Error CHIP:0x000000AC`. The 3H image prints none of connectedhomeip's ("Profile endpoints in the 3H image") | Nothing in the default image: `main` already compiled only the error level of connectedhomeip, with short error text |
| ESP-IDF error lines, UART0 | `esp_system`: the task watchdog report naming the tasks that did not feed it (the watchdog is configured to report, not to reset), start-up failures. `esp-tls`: TLS session failures of the cloud client with the mbedTLS code. The Wi-Fi library: its own error lines. Error names: where the Matter platform layer reports a failed ESP-IDF call it prints the name of the error (`ESP_ERR_...`) | The error and warning lines of every other ESP-IDF component are no longer compiled: drivers, NVS, network interface glue, OTA and image verification, Bluetooth host, Wi-Fi glue. Their failures still reach the caller as error codes |
| Matter General Diagnostics (endpoint 0) | `RebootCount`, `NetworkInterfaces` and the `BootReason` event, which the cluster always has, and `UpTime` and the `BootReason` attribute where the pinned data model enables them | Nothing. The boot reason separates power-on, brown-out, software reset, interrupt watchdog and completed update; a panic or a task watchdog reads `Unspecified` (that is how the pinned SDK maps the reset causes), so a growing `RebootCount` with an `Unspecified` boot reason is the remote sign of a crash |
| Matter Wi-Fi Network Diagnostics (endpoint 0) | BSSID, security type, Wi-Fi version, channel and RSSI | Nothing |
| Vendor cluster `0xFFF20000` (endpoint 1) | Transport state and fault, expired and rejected requests, RX errors, recoveries, malformed lines, readback age, denied lifecycle actions, MCU fault | Nothing |
| Matter event history | StartUp, ShutDown, BootReason, OTA state transitions and the other events of the clusters in use, for a controller that reads after the fact | The history is shorter: the three event buffers hold 1,024, 512 and 512 bytes instead of 4,096, 1,024 and 1,024. A subscribed controller receives every event as before |

Not kept: a core dump. It was measured (+12,092 bytes of flash, +1,472 bytes of static DRAM) and left out, see "Tried and rejected".

## 64-bit and floating-point formatting

Since ESP-IDF 6 the C library is picolibc, whose formatter has the conversions below; the rules
stay so that the firmware does not depend on the C library. Under newlib, the size-reduced formatter accepts one length modifier out of `h`, `l` and `L`. It has no `ll`,
`hh`, `j`, `z`, `t` or `q` and no positional arguments, and it does not fail on them: it prints
wrong text. The firmware therefore follows these rules.

- 64-bit integers are spelled with `decimal_u64()` and `decimal_i64()` from `main/decimal64.h`.
  The five places that printed a device identifier, a user identifier or POSIX time with an `ll`
  conversion use them (`miot_uart.c`, `xiaomi_ots.c`, `xiaomi_property_report.cpp`,
  `xiaomi_cloud.cpp`, `xiaomi_rpc.cpp`). `tests/decimal64_test.c` compares the helper with the
  full formatter of the host for 0, 1, the values around 2^32, 2^53 and 2^63, `UINT64_MAX`,
  `INT64_MIN`, every power of two and of ten and a pseudo-random sweep, and checks the buffer
  bounds.
- `tools/check-printf-formats.py`, run by `tools/run-host-tests.sh`, fails when a firmware source
  under `main/` or `components/` contains one of the unsupported conversions or an `<inttypes.h>`
  name that expands to one (`PRIu64`, `PRIdMAX`, `PRIu8`, ...).
- Floating-point conversions keep working. ESP-IDF references the floating-point halves of the
  formatter (`_printf_float`, `_scanf_float`) whenever the size-reduced formatter is selected, and
  `tools/verify-firmware.py` fails the build if the linker map does not contain both. They are
  needed: the JSON library prints a non-integer number with `%1.15g` and reads it back with
  `%lg` (a `get_properties` reply with a temperature such as `23.6`).
- `strtod`, `strtol`, `strtoll` and `strtoul` are ordinary library functions and are not affected.
- The SDK's own sources were not audited line by line. The same connectedhomeip, esp-matter and
  ESP-IDF code runs with this formatter on the ESP32-C2, where it is the default, and
  connectedhomeip prints 64-bit identifiers as two 32-bit halves for this reason.

## How the budget is enforced

`tools/build-firmware.sh` writes the size summary, the per-archive sizes, the connectedhomeip
build flags and the stack-usage data of every build next to the image. `tools/verify-firmware.py`
then

- fails when the file functions of mbedTLS are on (`MBEDTLS_FS_IO`): they are off through a
  dependency, which no line of `sdkconfig.defaults` can hold;
- fails when the signed image is larger than the stock application slot, 0x160000 bytes, or
  when the slots of the partition table are not of that size;
- fails when the configuration, the partition table the build produced and the table in the
  repository do not describe the stock layout ([STORAGE_MAP.md](STORAGE_MAP.md));
- fails when the size-reduced formatter is linked without its floating-point support;
- fails when the clusters and device types the image can instantiate are not exactly the
  product's, or when a byte of the Level Control, Scenes Management or Colour Control
  implementations is linked (`tools/matter_clusters.py`, "Three unused clusters");
- fails when an image without `CONFIG_XIAOMI_BLE` links any part of the Bluetooth LE coordinator
  or any of its six redirected NimBLE functions, or when an image with the option lacks one
  (`tools/xiaomi_ble.py`, "The vendor's Bluetooth LE side, as an option");
- reports, in `verification.json` and in the log, the raw image size, the signed size, the bytes
  left in the stock slot, how far the raw image can grow before the signed image needs another
  64 KiB step, and static DRAM and IRAM use.

The build workflow runs it for the one image of the 3H, which carries `CONFIG_XIAOMI_BLE`, and
uploads its evidence as the `size-evidence` artifact; a run started by hand with `ab_kconfig`
adds the A/B build's sizes and map. `tools/check-sdkconfig.py` fails the build when a line of
`sdkconfig.defaults` (or of the model's Kconfig fragment) is not the effective value: Kconfig
ignores an unknown or renamed option without a message. That check found two lines that never had
an effect (two Thread cluster options that do not exist without OpenThread); they were removed.

The release workflow uses the same two tools, so a release that does not fit the stock slot fails
verification.
