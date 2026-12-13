# Size study: the vendor's Bluetooth LE side (issues #14 to #17)

A measurement, not a feature. It answers whether the Bluetooth LE work of issues #14, #15, #16
and #17 fits into the two images, and what would have to be freed. It was made on the branch
`exp/ble-size`, which is not meant for `main`: the probe code, the measurement job and
`tools/size-study/` exist only there, to produce the figures below. Nothing here ran on
hardware, and nothing was derived from the manufacturer's firmware: the sources are this
repository's documents, the pinned SDKs and the vendor's public repositories named in
[XIAOMI_BLE_WIFI_PLAN.md](XIAOMI_BLE_WIFI_PLAN.md).

This page is the record of that study, brought to `main` on 2026-11-30 together with the three
levers it classes as safe. The study's own text and figures are as they were measured; what has
happened to a lever since, and the two places where the study was wrong, stand in the
paragraphs marked "Since the study". Figures of the image built with the earlier binary MCU link,
which the MIIO extensions replaced, are removed.

## Starting point

The head of `feat/cloud-regions`, figures of run 46324318546, reproduced to the byte by the two
reference builds of this study ([SIZE_BUDGET.md](SIZE_BUDGET.md) explains the limits). `main`
has since taken that branch in with the same firmware sources and configuration, and it builds
to the same figures (run 46395871317).

| | Default image |
|---|---:|
| Raw image | 1,406,073 |
| Raw growth left before the signed image leaves the slot | 35,639 |
| Static DRAM, of 124,580 | 116,152 (8,428 left) |
| Static IRAM, of 131,072 | 81,611 (49,461 left) |

IRAM is not scarce: what the size tool shows as unused IRAM becomes heap at run time, but
49 KB of the region are free for code. Static DRAM is the tight resource.

## 1. What the issues need

"Repository" means stated in this repository's documents; "public" means the vendor's public
headers (`mible_server.h`, `mible_beacon.h` and the list of files of the common library);
"unknown" means it cannot be settled without a capture from a real unit.

| Issue | Piece of firmware | Known from | Unknown without a unit |
|---|---|---|---|
| #14 advertiser and host shared | One GAP coordinator on the single NimBLE host: admission, stop, wait for the stop, restore, for every path by which Matter opens its window | Repository (plan, "SDK integration that a thin wrapper misses") | How long each advertisement must stay on air for either phone application to find the unit |
| | The vendor advertisement: service data under the 16-bit identifier FE95 with frame control, product number, frame counter, address and capability; an unprovisioned and a provisioned form | Public (beacon header: the fields and the 31-byte limit); repository (two states) | The product number of this model, the capability and frame-control values a unit sends, whether anything is in the scan response |
| | Coexistence: alternating, not simultaneous. The classic ESP32 has no extended advertising, so a second advertising set does not exist ([MIIO_COEXISTENCE.md](MIIO_COEXISTENCE.md)) | Repository, pinned ESP-IDF | Whether a combined advertisement would be recognised (a hypothesis in the repository) |
| | Session revocation when the other stack takes the radio | Repository | |
| #15 GATT service and routing | One more primary service beside Matter's, handed to the BLE manager before the stack starts (`ConfigureExtraServices`), with its own routing of writes, subscriptions and disconnects | Repository, pinned SDK | The characteristics of this model: their identifiers, properties and number. The public headers describe a control point, an authentication channel and, for Wi-Fi models, a configuration channel, but they belong to a library for another chip |
| | Fragmentation and reassembly, bounded | Repository (requirement) | The framing itself: header, acknowledgement, largest frame |
| | Connection and generation tracking | Repository | |
| #16 registration and login | An authentication-provider interface, a synthetic provider for tests, the real provider | Repository | Which authentication this model uses, its messages, opcodes and status values: the issue itself is blocked on a transcript |
| | Cryptography | Public: the common library consists of AES-CCM and HKDF over SHA-256; the authentication library is closed. This image already links ECDH and ECDSA on P-256, HKDF, AES-CCM, SHA-256 and HMAC for Matter | Whether those primitives are the ones used, and whether link-layer pairing (the NimBLE security manager, not linked today) is needed |
| | State: 12 bytes of registration material (already a field of the enrollment record), the transient bind key, the roles of PSK and LAN token | Repository | |
| #17 provisioning | Decoder of the typed fields. Public sizes: user 8 bytes, SSID up to 32, password up to 64, time 4, domain 2, time zone up to 32, type up to 32, bind key up to 64, country 2: about 250 bytes decoded | Public; repository (the account number is little-endian, 64 bit) | Whether this model sends exactly these fields, and their encryption envelope |
| | A producer for the Wi-Fi broker (lease, validation, association, address, persistence, rollback); the broker is in the image | Repository ([WIFI_BROKER.md](WIFI_BROKER.md)) | |
| | Status notifications 2 and 3; 6 never as success | Repository | |
| | Buffers: one reassembly buffer of about 512 bytes and the decoded candidate, for the time of one session; they can be heap | Derived from the public sizes | The largest frame a phone sends |

## 2. The skeleton, measured

The probe (`main/ble_size_probe.c`, `main/ble_size_probe_glue.cpp`, `CONFIG_BLE_SIZE_PROBE`, off
by default) is the minimum the issues share: one more primary GATT service with five
characteristics (one read, two write-and-notify, one write, one notify; the identifiers are
placeholders), stub handlers with invented answers, a fixed receive buffer of 256 bytes, a GAP
listener that tracks the connection and its subscriptions, and an advertiser that alternates
with Matter's on a timer (stop, set data, start; then ask Matter for its advertisement again).
It implements no vendor protocol. At run time it does nothing: every entry point returns while a
flag that no code sets is false, so it registers no service and advertises nothing; the flag is
volatile only so that the compiler keeps what is measured.

Run 46334476505.

| Build | Raw image | Change | Static DRAM | Change | IRAM | Left before the slot limit |
|---|---:|---:|---:|---:|---:|---:|
| Default, reference | 1,406,073 | | 116,152 | | 81,611 | 35,639 |
| Default with the probe | 1,408,289 | +2,216 | 116,504 | +352 | 81,611 (0) | 33,423 |
| Default with the probe and the security manager | 1,433,453 | +27,380 | 116,520 | +368 | 81,611 (0) | 8,259 |

- **The skeleton costs about 2.2 KB of flash, 352 bytes of static DRAM and no IRAM**, and the
  image still fits. Where it is, in the linker map: the probe's C file 897 bytes of code, 260 of
  constants and 321 of data (256 of them the buffer); the glue 345; the BLE manager's
  `ConfigureExtraServices`, linked for the first time, 554; the rest is alignment.
- Of the 352 bytes, 256 are the buffer and 24 the six identifiers, which the usual NimBLE macro
  places in RAM. With the buffer on the heap for the time of a session and constant identifiers,
  the static cost is under 100 bytes.
- **Link-layer pairing costs 25,164 bytes more** (the NimBLE security manager, 24,511 of it in
  `libbt.a`), and 16 bytes of static DRAM.
- **Heap, estimated, not measured.** Registering the service adds 14 attributes (one service,
  five characteristics with their values, three subscription descriptors) to NimBLE's attribute
  table, the subscription state per connection, one timer and the service list: under 1 KB, for
  the life of the unit. Notifications use the message blocks NimBLE already allocated. No task
  is added. A real session adds its reassembly buffer and decoded candidate, about 1 KB, while
  it lasts. What the heap looks like with Matter, TLS and a vendor session together can only be
  measured on a unit.

## 3. What could pay for it

Run 46334486521, each row one build against the reference build of the same run, on the image
for this project's MCU firmware of that time. Negative is smaller. "Earlier" rows were
measured for [SIZE_BUDGET.md](SIZE_BUDGET.md) on the default image and are quoted, not repeated;
"map" rows are sums from the linker map of the reference build, not builds.

### Safe: nothing existing or certified depends on it

| Lever | Flash | Static DRAM | IRAM | What is lost |
|---|---:|---:|---:|---|
| Directory functions of the VFS (`VFS_SUPPORT_DIR=n`) | -1,120 | 0 | 0 | `opendir` and the like; no source of the image uses them and no file system is mounted |
| Key parsing nobody uses (`MBEDTLS_FS_IO=n`, `MBEDTLS_PK_PARSE_EC_EXTENDED=n`, `MBEDTLS_PK_PARSE_EC_COMPRESSED=n`) | -808 | -56 | 0 | Reading keys and certificates from files, elliptic-curve keys with explicit parameters or compressed points. Matter uses uncompressed P-256; a server key in another form would fail to parse, which makes this the least certain row of this table |
| Unused NimBLE services and procedures (twelve `BT_NIMBLE_*_SERVICE=n`, `DTM_MODE_TEST=n`, `EXTRA_ADV_FIELDS=n`, `SM_SIGN_CNT=n`, `CHK_HOST_STATUS=n`) | -248 | 0 | 0 | Nothing in use: the linker had already dropped almost all of it |
| **Together (sum of the rows, not built together)** | **about -2,180** | **-56** | **0** | |

Since the study: the three are applied ([DECISIONS.md](DECISIONS.md),
2026-11-30). Built together they measure 2,112 bytes of flash and 56 of static DRAM on the
default image, with no IRAM (run 46512698120 against run
46395871317; [SIZE_BUDGET.md](SIZE_BUDGET.md), "Three safe levers"). Two statements of the table
do not hold for this configuration:

- `MBEDTLS_FS_IO` depends on `VFS_SUPPORT_DIR`, so the build of the first row had already lost
  it, and it frees nothing: no file function of mbedTLS was in the image. The 808 bytes of the
  second row are the explicit curve parameters alone.
- A key with a compressed point does not fail to parse. `MBEDTLS_PK_PARSE_EC_COMPRESSED` guards
  a path of the PSA key representation that is not compiled here; points are read by the curve
  code, compressed ones included, as before. What is given up is a key whose curve is written
  out as explicit parameters, which RFC 5480 does not allow in a certificate.

### Measured, but with a price or a risk

| Lever | Flash | Static DRAM | IRAM | What is lost, or why it is risky |
|---|---:|---:|---:|---|
| No error lines from the Matter stack (`CHIP_LOG_DEFAULT_LEVEL_NONE`) | -43,388 | -8 | 0 | The error reporting of the Matter stack on UART0. Kept on purpose so far; an owner's decision. Progress and detail lines are already not compiled, so this is the only log level left to lower |
| Assertions compiled out (`COMPILER_OPTIMIZATION_ASSERTIONS_DISABLE`) | -9,660 | +16 | -1,968 | Failed internal checks of lwIP (3.7 KB of it), FreeRTOS, the heap and the Bluetooth host no longer stop the unit; it runs on with the state that failed the check |
| lwIP without loopback interface and fragmentation (`LWIP_NETIF_LOOPBACK=n`, `LWIP_IP4_FRAG=n`, `LWIP_IP6_FRAG=n`) | -1,508 | -464 | 0 | Sending datagrams larger than the MTU, and traffic to the unit's own address. Whether Matter's large messages need the first cannot be judged without a unit |
| NimBLE without privacy functions and host flow control (`BT_NIMBLE_HS_PVCY=n`, `BT_NIMBLE_HS_FLOW_CTRL=n`) | -644 | -8 | 0 | Flow control protects the host's buffers from the controller on this chip; a stalled commissioning is the failure, not testable here |
| One connection and no scan features in the controller (`BTDM_CTRL_BLE_MAX_CONN=1`, `BT_NIMBLE_MAX_CONNECTIONS=1`, three scan options off) | -24 | 0 | 0 | Flash: nothing. It would free heap (connection tables), which only a unit can show, and it rules out a vendor and a Matter connection at once |
| Ten unused elliptic curves and client session tickets (earlier, run 46081367247) | -7,376 | -40 | 0 | Both are visible in the TLS ClientHello of the Cloud client |
| Names of ESP-IDF errors (earlier) | about -7,900 | 0 | 0 | Fifteen error lines of the Matter platform layer print `UNKNOWN ERROR` |
| Silent panic (earlier) | -1,844 | 0 | -84 | The register dump and backtrace, the only crash evidence |
| connectedhomeip object pools on the heap (earlier, run 46136673391) | +260 | -25,744 | 0 | The pools lose their upper bounds; rejected in the decision record of SIZE_BUDGET.md |
| Level Control, Scenes and Colour Control out (map) | about -22,800 | about -6,300 | 0 | Not possible by configuration: link error, esp-matter references them unconditionally. It would need a patch of the SDK, and Scenes belong to what a controller may expect |
| ARIA cipher out of mbedTLS (map) | about -2,300 | 0 | 0 | Changes the cipher suites offered in the ClientHello |
| Flash drivers of other vendors out (map) | 0 | about -520 | about -1,270 | The flash chip of the units is not recorded in this repository |
| Property cache of the UART engine compacted (map and SIZE_BUDGET.md) | 0 | about -5,000 to -6,900 | 0 | Replaces two documented limits by a joint one; left to the owner |

Since the study: the row "Level Control, Scenes and Colour Control out" is applied
([DECISIONS.md](DECISIONS.md), 2026-11-30). It was not possible by configuration because
esp-matter did not follow its own three options; a patch of two of its files makes it follow
them, and no endpoint of the purifier has the clusters, so nothing a controller can see
changes. Measured, not estimated: 24,496 bytes of flash and 6,272 of static DRAM on the
default image, no IRAM ([SIZE_BUDGET.md](SIZE_BUDGET.md), "Three unused
clusters"). The row's concern that "Scenes belong to what a controller may expect" does not
apply to this product: the unit never announced a Scenes Management cluster.

Already applied, with nothing left to take: the size-reduced formatter of the C library, `-Os`
for every library including connectedhomeip, the unused NimBLE roles, the unused Matter clusters
that can be removed, the TLS server role and unused key exchanges, the log levels of ESP-IDF.
No static table of a size that matters can move to flash: the large static objects are the
Matter server, the interaction model engine and the property cache, all written at run time.

## 4. Verdict

The estimate for the real logic is by analogy with code of the same kind already in the image
(linker map of the reference build): the OTS codec and Cloud session 4.8 KB together, the MIIO wire format 1.0 KB, the
RPC dispatcher 4.3 KB, the Wi-Fi broker's platform side 6.7 KB.

| Part | Flash, estimated | Basis |
|---|---:|---|
| Coordinator with stop acknowledgement and both advertisement forms (#14) | 1,500 to 2,500 | The probe's advertiser is about 400 bytes without any state machine |
| Framing, reassembly, routing beyond the stubs (#15) | 1,500 to 2,500 | MIIO wire format and its dispatcher |
| Registration and login state machines, provider interface, persistence; primitives reused (#16) | 3,000 to 5,000 | OTS codec and Cloud session; the least certain figure, because the protocol is unknown |
| Field decoder, broker producer, status notifications (#17) | 1,500 to 2,500 | The broker is linked; the producer is a client of it |
| **Real logic** | **7,500 to 12,500** | |

| | Default image |
|---|---:|
| Raw growth available today | 35,639 |
| Skeleton, measured | 2,216 |
| Real logic, estimated | 7,500 to 12,500 |
| **Parity without link-layer pairing** | **9,700 to 14,700** |
| Left afterwards, without any lever | +20,900 to +25,900 |
| Left afterwards, with the safe levers (about 2,180) | +23,100 to +28,100 |
| The same with the levers as measured since (2,112) | +23,100 to +28,100 |
| The same without the three unused clusters as well (24,496) | +47,500 to +52,500 |
| Parity if link-layer pairing is needed (+25,164) | 34,900 to 39,900 |
| Left afterwards, with the safe levers | +2,900 to -2,100 |
| Static DRAM: left today / after parity (about 100 to 350 bytes) | 8,428 / about 8,100 |
| IRAM | no cost |

- **The default image has room** for parity without pairing, with 20 KB to spare and no lever.
- **If pairing is needed, the default image fits on safe levers only at the low end of the
  estimate.**
- Static DRAM and IRAM are not the obstacle, provided session buffers are heap. The heap itself
  is unmeasured.

Recommendation:

1. Apply the three safe levers when the work starts; they are free. (Since the study: applied,
   see section 3.)
2. Build #14 and #15 first on the default image, and measure again after each: the estimate for
   #16 is the uncertain one and is blocked on a transcript anyway.
3. Settle from a capture whether the vendor's service needs link-layer pairing before anything
   else is designed: it is 25 KB, more than every other part together.

## Unknown without hardware

- The characteristics, the framing, the authentication and whether pairing is needed (#15, #16).
- The advertisement values of this model, and the timing at which both phone applications still
  find a unit that alternates.
- Heap: free memory and fragmentation with Matter, TLS and a vendor session at once.
- Whether the features given up by a risky lever are in use on a real network.

## Method

- Branch `exp/ble-size` from the head of `feat/cloud-regions`; probe and measurement job on that branch.
- The build workflow, started by hand with the input `study`, builds the variants of
  `tools/size-study/<study>.list` with `tools/size-study/run.sh`: a variant is a Kconfig fragment
  appended last to the configuration of one of the two images. Every variant is a
  complete build by `tools/build-firmware.sh`; the options of every fragment were checked to be
  effective in the resulting configuration. The artifact of a run holds, per variant, the size
  summary, the per-archive sizes, the configuration, the linker map and a table of all variants.
- Run 46334476505 (`probe`): six builds. Run 46334486521 (`levers`): nine builds. The reference
  builds of both runs equal run 46324318546 in raw size, static DRAM and IRAM.
- "Left before the slot limit" is 1,441,712 (the reference raw size plus the growth the verifier
  reported for it) minus the raw size; the variant that exceeded it was refused after linking,
  and its signed size is the size of the file the build produced.
- Attribution by object file is the difference of two linker maps.
- The workflows of this repository do not start on a push to this branch; no other run was
  started, and no pull request was opened.
