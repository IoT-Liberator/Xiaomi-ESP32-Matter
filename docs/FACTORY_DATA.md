# Matter factory data

Each appliance generates its own Matter setup passcode, discriminator and
verifier on first start. The image supplies a shared development attestation
chain. The device keeps its setup record through firmware updates and local
factory resets. The record is separate from Xiaomi enrollment, the miIO LAN
token and the credentials a Matter controller issues to join its fabric.

| Component | Source |
|---|---|
| Who writes the factory data | The unit itself, at its first start, into the device-record range ([STORAGE_MAP.md](STORAGE_MAP.md)) |
| Commissionable data | per unit, drawn on the unit |
| Passcode | on the unit, in the record: the owner reads the onboarding payload from the unit |
| Attestation | one test certificate and key for all units, compiled into the image |
| Implementation of `main/matter_factory.h` | `main/matter_factory.cpp` over `main/factory_record.c`, `main/factory_entropy.c`, `main/onboarding_payload.c` and `main/attestation_common_data.c` |
| Attestation provider (Kconfig) | `CONFIG_CUSTOM_DAC_PROVIDER`, set by `sdkconfig.defaults` |
| Checked by `tools/verify-firmware.py` | that provider and no other; all of the symbols linked; the key of the chain in the binary |

## The record

One record per unit, drawn once. Everything is stored in the namespace `chip-factory` of the
device-record partition (`STORAGE_FACTORY`).

| Field | Size | Where the value comes from | Stored as |
|---|---|---|---|
| Passcode | 27 bits, 1 to 99999998 without the twelve values the specification excludes | 27 random bits, drawn again until they are a valid passcode (uniform over the valid ones; about three draws in four succeed) | in the seal only |
| Discriminator | 12 bits | random | seal; key `discriminator` (u32) |
| PBKDF2 iteration count | 1000 | constant (`FACTORY_RECORD_ITERATIONS`), below | seal; key `iteration-count` (u32) |
| Salt | 32 bytes, the largest the specification allows (16 to 32) | random | seal; key `salt` (text, base64) |
| SPAKE2+ verifier | 97 bytes: w0, then L as an uncompressed point | computed on the unit by the Matter stack's own `Spake2pVerifier::Generate()` from passcode, salt and count | seal; key `verifier` (text, base64) |
| Unique id for the rotating device id | 16 bytes | random | seal; key `rd-id-uid` (blob) |
| Serial number | 12 characters | the station MAC address in hexadecimal, read from eFuse at every start | key `serial-num` (text) |
| Vendor id, product id | | `CONFIG_DEVICE_VENDOR_ID`, `CONFIG_DEVICE_PRODUCT_ID` of the image | keys `vendor-id`, `product-id` (u32) |
| Vendor name, product name, hardware version and its text | | constants of the image | keys `vendor-name`, `product-name`, `hw-ver-str` (text), `hardware-ver` (u32) |

The SDK's `ESP32FactoryDataProvider` reads the instance information and
commissioning parameters from NVS. A separate attestation provider uses
the development chain compiled into the image.

- The record includes the original passcode so the appliance can display
  the onboarding payload again. The stack reads its verifier. The passcode
  stays out of logs, discovery, Cloud and public Matter attributes.
- The serial number derives from the Wi-Fi station MAC on each boot.
  Xiaomi's device ID stays outside the Matter Basic Information cluster.
- The unique ID is present in the record even with rotating device ID
  disabled in the current configuration.

### Record creation and recovery

The [record implementation](../main/factory_record.c) stores a 164-byte
NVS blob under `3h-record`. This authoritative copy, called the seal, has
a format marker, version and CRC-32. The provider's individual keys are
derived copies. The device writes missing or inconsistent copies and
verifies them by reading them back.

| Condition at startup | Result |
| --- | --- |
| Missing record | Generate the values, compute the verifier, store and check the seal, then populate the provider's keys. |
| Valid record | Reuse the values. Matching copies require no write. |
| Unsupported version, malformed seal, bad CRC or invalid fields | Preserve the record and leave Matter offline. |
| Storage error or unexpected key type | Stop initialization. Only a missing record permits generation. |
| Initial seal fails readback | Remove the failed write and report failure. A later startup can try again. |
| Entropy source unavailable | An existing valid record can still start. Initial generation and renewal require entropy. |

If NVS discards a damaged entry and reports the seal as absent, the next
successful generation produces a new onboarding payload. The operational
credentials of existing fabrics are independent of this payload.

### Storage and factory reset

The [storage map](STORAGE_MAP.md) places `chip-factory` in the device
records partition. The Matter key-value store uses a separate partition,
so the capacity checks in `main/matter_store_gate.c` apply to Matter's
operational data independently. A factory reset removes fabric data and
rewrites the Wi-Fi journal while keeping the setup record. A reboot,
application update or change of boot slot also preserves the record.

### Replacing the record

The purifier supports [onboarding renewal](MIIO_LAN.md#new-onboarding-values-matterreset_onboarding)
through authenticated LAN. Renewal changes the pairing values for a future
commissioning window. Existing controllers continue to use their operational
credentials over CASE. Wi-Fi and Xiaomi enrollment stay in place.

Renewal requires confirmation of the current manual code and, for a
commissioned appliance, `keep_fabrics: true`. The current image must be
confirmed, updates and MCU jobs must be idle and a restart must be available.
The unit writes and checks the `3h-renew` marker containing the current
seal's CRC. It closes the commissioning window and schedules a restart
four seconds after the request. If the marker write fails after restart
admission, the request reports failure and reboot keeps the old record.

| Renewal step | State after interruption |
| --- | --- |
| Generate and verify a new seal under `3h-next` | `3h-record` stays active. A valid candidate can be reused. |
| Erase `3h-record` | The verified candidate supplies the record. |
| Copy the candidate to `3h-record` and check it | The new record is authoritative. |
| Remove `3h-next` and `3h-renew` | Startup cleans up stale markers and candidates. |

If entropy is unavailable, the old setup remains valid and renewal can
resume on a later boot. The RPC response contains no pairing values.
Read the updated payload after restart through the local onboarding path.

## Entropy

The [entropy adapter](../main/factory_entropy.c) checks that Wi-Fi has
not initialized and the Bluetooth controller is idle before calling
`bootloader_random_enable()`. This enables the SAR ADC entropy source
during record creation, before the radio starts. `factory_entropy_fill()`
rejects reads outside this interval. `factory_entropy_close()` disables
the source after the record and provider checks.

The host platform model checks call order and makes out-of-window reads
fail. The tests cover the firmware's use of the entropy API. They cannot
measure the physical entropy source.

## The common test attestation

The release images share **one test chain**. Controllers can identify the
test vendor and product, but this chain cannot prove an individual unit's identity.

- **What it is.** The development device attestation certificate that the pinned connectedhomeip
  publishes for this project's vendor and product id ("Matter Test DAC 0008", vendor 0xFFF2,
  product 0x8001), its private key, the test intermediate above it ("Matter Test PAI") and the
  test certification declaration for the pair. The intermediate chains to the SDK's test
  authority ("Matter Test PAA", no vendor id), which commissioners trust only as a test
  authority. It is the chain the SDK's own example credentials present for this product id.
- **Why an existing certificate and not a new one.** A new certificate would have to be signed
  with the same published intermediate key, would be trusted exactly as much, and could not be
  reproduced byte for byte (its signature is randomised). The published one is a function of the
  SDK commit.
- **How it gets into the image.** `tools/gen-common-attestation.py --sdk <connectedhomeip>`
  reads the five files from the SDK and writes `main/attestation_common_data.c`. It refuses a
  chain whose certificate is not for the image's vendor and product id, whose key does not belong
  to the certificate, whose certificate is not signed by the intermediate, whose intermediate is
  not issued by the SDK's test authority (identified by the SHA-256 of its certificate, fixed in
  the tool), or whose declaration does not cover the ids. With `--check` it writes nothing and
  fails when the committed file differs; CI runs that against the installed SDK.
  `tests/common_attestation_test.py` makes the same checks from the committed file alone.
- **Trust scope.** The SDK publishes the development key. Anyone with the
  SDK can present this attestation. A commissioner may warn about an
  uncertified device or reject it. A production certificate requires a
  separate private key and provisioning process.
- **In every image.** `tools/verify-firmware.py` fails an image that does not link the five
  constants or does not contain the 32 bytes of the key: an image must present the chain it was
  verified with.
- **Fail closed.** Before Matter starts, the unit reads the three certificates through the
  provider and signs a challenge with the key. If that fails, Matter does not start; the UART
  service continues, as with any image without usable factory data.

## The onboarding payload

The [encoder](../main/onboarding_payload.c) builds two representations
of the same record.

| Format | Contents |
| --- | --- |
| Matter QR | Version 0, image vendor and product IDs, standard commissioning, BLE and on-network discovery flags, discriminator and passcode. The text has an `MT:` prefix and 19 base-38 characters. |
| Manual code | 11 digits with the short discriminator and a Verhoeff check digit. |

The discovery flags describe supported methods. The [BLE policy](SERVICE_LIFECYCLE.md)
and commissioning window determine which ones are available at a given moment.

An authenticated local miIO client can request the [onboarding payload](MIIO_LAN.md#matter-onboarding-payload-matterget_onboarding)
when the LAN service and factory record are ready. The [3H panel](MIIO_EXTENSIONS.md)
can display pairing information with a compatible MCU. Cloud RPCs and public
Matter attributes do not publish setup codes. Keep both representations private.

The [Matter LAN token extension](MIIO_LAN_TOKEN_MATTER.md) serves the reverse
direction. It requires an existing fabric administrator and provides the
miIO device credential. It cannot commission a first Matter fabric.

## The first start

The purifier starts boot accounting and the MCU link, then initializes
Matter storage. Before enabling the radio, it opens the entropy source,
creates or checks the record and verifies the attestation provider.
The runtime then registers the provider, creates the node, installs the
Wi-Fi broker and endpoints, and starts Matter.

Factory setup precedes the main loop's [boot health](BOOT_HEALTH.md)
deadline. If initial generation lacks entropy, or the device cannot store a valid
record or verify its provider, Matter stays offline. A trial image must still meet
both the local health and reachability conditions. Any committed record
survives a return to the previous slot.

## Cost

The record uses 33 NVS entries and renewal temporarily requires 42 entries.
See the [storage map](STORAGE_MAP.md) and [application budget](SIZE_BUDGET.md).

## Tests

| Test | What it covers |
|---|---|
| `tests/factory_record_test.c` | Ranges; excluded passcodes drawn again; determinism under an injected generator; no draw without a bracket; power cut before each write; copies rewritten from the seal; a seal that is not understood is kept; read-back failures; a factory reset on the storage map; the start step and its order; a renewal: drawn at the start that finds the mark, the old values kept without entropy, a stale mark or candidate removed, and a power cut before every write and erase of it. The reference verifier in it (OpenSSL) reproduces the SDK's published test verifier |
| `tests/factory_entropy_test.c` | The bracket against a platform model that aborts on a read without a source |
| `tests/onboarding_payload_test.c` | The encoders against the SDK's vectors; every single-digit error and adjacent transposition changes the check digit |
| `tests/common_attestation_test.py` | The committed chain; refused variants; the file against the SDK when one is at hand |
| `tests/factory_data_test.py` | Source rules: one generator, behind the bracket; nothing of the record logged; local onboarding access; parameters inside the specification; the instance description |
| `tests/miio_rpc_test.cpp` | The onboarding methods are LAN only, absent on the Cloud path and when the record cannot be read, nothing of it in `miIO.info`; `matter.reset_onboarding` with each refusal, the restart admitted before the mark, nothing of the record in its answer |
| `tests/matter_onboarding_client_test.py` | The reference client against the firmware's codec, replay rules and dispatcher on the loopback address: authentication, replay, stale and foreign requests, discovery; `--reset` waits for the restart and reports a start that kept the old payload |
| `tests/storage_layout_test.py` | The rules of the verifier: provider option, symbols, the bytes of the key |
| `tests/boot_health_test.c` | A first installation draws its record before the radio; faults at its writes; an image that cannot draw one |
| `tests/nvs_sizing_test.py` | The record's 33 NVS entries and the 9 of a renewal, compared with the source that writes them |

The provider in `main/matter_factory.cpp` uses the real Matter SDK. A
previous 3H build commissioned successfully in Apple Home with this
development attestation and a locally generated setup record. Controller
acceptance varies with the ecosystem's attestation policy. Host fixtures
exercise the renewal sequence and interrupted writes independently of
physical radio and flash behavior.
