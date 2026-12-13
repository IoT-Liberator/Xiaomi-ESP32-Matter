# Matter factory data

Where a unit gets the data Matter needs before it can be commissioned: the commissionable data
(passcode verifier, discriminator), the device attestation credentials and the instance
information. Nobody provisions a unit: it comes from the manufacturer's firmware by an
application update, and no cable is involved. So the unit makes its own record, and the
attestation is part of the image. Implemented and tested on the host; built by CI. **Nothing here
has run on a device, and no commissioner has seen the attestation chain presented by this
firmware.**

| | |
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

Key names, types and encodings are the ones `ESP32FactoryDataProvider` and `ESP32Config` of the
pinned connectedhomeip read (`src/platform/ESP32/ESP32FactoryDataProvider.cpp`,
`ESP32Config.cpp`): `ReadConfigValue` is `nvs_get_u32`, `ReadConfigValueStr` `nvs_get_str`,
`ReadConfigValueBin` `nvs_get_blob`; salt and verifier are base64 text in buffers of exactly the
size these values need. So **the commissionable data and the instance information go through the
stack's provider unmodified**. The attestation cannot: that provider
reads certificate and key from the same namespace, and the only constant it can be handed is the
certification declaration (`CONFIG_ENABLE_SET_CERT_DECLARATION_API`). The attestation therefore
has a provider of its own, the smallest possible: five functions over constants (below).

Decisions:

- **The passcode is stored.** The owner has to be able to read the onboarding payload again
  later, and a verifier cannot be turned back into a passcode. The record is therefore a secret
  of the same weight as the passcode on a sticker: it is never logged, it is not part of
  `miIO.info` or of discovery, it never travels over Matter or to the Xiaomi Cloud, and the one
  way out is the authenticated LAN method below. The stack never sees it either: the stack's
  provider answers "not implemented" for the passcode and reads the verifier.
- **1000 iterations**, the specification's minimum (1000 to 100000). A higher count slows down
  whoever holds a verifier and wants the passcode. Here the passcode is stored beside the
  verifier, so a higher count would protect nothing and only lengthen the first start.
- **The serial number is the MAC address**, not the Xiaomi device id. Both are stable and
  readable without a write; the MAC is already visible to everybody on the network and in
  `miIO.info`, while the device id is the unit's identity towards the Xiaomi Cloud and has no
  business in the Basic Information cluster of every Matter controller. It is not part of the
  seal: it is derived at every start and its key rewritten if it differs.
- **The unique id is drawn and stored although nothing reads it today**
  (`CONFIG_ENABLE_ROTATING_DEVICE_ID` is off, so the provider's getter returns an error before it
  looks). Enabling the feature later must not need a new record.

### Once, and as a whole

The record itself is **one NVS blob**, the seal: key `3h-record`, 164 bytes, with a format
marker, a version and a CRC-32. NVS replaces a value by writing the new copy before it removes
the old one and checks every entry with its own CRC, so after a loss of power the seal is absent
or complete. The keys the provider reads are **copies** derived from the seal (and from the
image's constants and the MAC address) at every start; a copy that is missing, of another type or
different is rewritten, and a copy never decides anything.

| What the start finds | What it does |
|---|---|
| No seal (`ESP_ERR_NVS_NOT_FOUND`) | Draws a record, computes the verifier, writes the seal, reads it back and compares, then writes the copies and reads each back |
| A valid seal | Nothing is drawn or computed. Copies that agree are not written again: a normal start writes nothing |
| A seal it does not understand: another length, marker or version, a wrong CRC, a passcode or discriminator out of range | **Leaves it alone** and does not start Matter. It may be the record of a newer image; replacing it would silently change the unit's passcode |
| Storage that cannot be read, or the key with another type | Does not start Matter. An unreadable record is not "no record" |
| The seal does not read back as written | Removes it again and reports failure: it was never a record, and the next start draws one |
| No true random numbers (the entropy bracket did not open) | Draws nothing, writes nothing, does not start Matter |

A power cut during the first start therefore leaves either no record (the next start draws one,
with other values) or the complete seal (the next start finishes the copies, with the same
values). `tests/factory_record_test.c` cuts the power before each of the thirteen writes in turn
and checks both, and that no second record is ever drawn while one exists.

Two consequences to know:

- If flash damage destroys the seal in a way NVS detects, NVS drops the entry and the unit sees
  "no seal": the next start draws a **new** record. Existing fabrics are not affected (they do
  not depend on the passcode), but the onboarding payload changes, and the owner reads the new
  one over the LAN.
- A unit whose seal is not understood stays without Matter until an image that understands it is
  installed. During a trial that hands the unit back ([BOOT_HEALTH.md](BOOT_HEALTH.md)); for a
  confirmed image it needs an update. A renewal does not touch a seal it does not understand: the
  mark names the CRC of a valid seal.

### The record and the gate in front of Matter's storage

Every NVS write of the image passes `main/matter_store_gate.c`, which weighs writes to the
partition of Matter's key-value store and lets every other partition through
([STORAGE_MAP.md](STORAGE_MAP.md), "The Matter store never runs out of space"). The record is not
in that partition but in the device-record range. Its handle is opened on the factory role's
label, so the gate does not track it and none of its writes is weighed or can be refused by the
rule; nothing of the factory data writes to Matter's partition. Reading the payload opens the
namespace read-only. Tests pin both: the record's entries are in the factory partition alone, and
the record's source reaches NVS through the factory role only.

### What does not change it

- **A Matter factory reset.** It erases the namespaces `chip-config`, `chip-counters` and
  `CHIP_KVS`, which are in `coredump`, and rewrites the Wi-Fi journal
  ([STORAGE_MAP.md](STORAGE_MAP.md), "What a Matter factory reset erases"). The record is in
  `chip-factory` in the device-record range. Tested: the three erases run against the
  storage map, after which the start finds the same record and writes nothing.
- A restart, an update, a return to the previous application slot, a later installation of one of
  this project's images: the record stays in the device records and is used again. The unit keeps
  its onboarding payload for life unless its owner replaces it (next section).

### Replacing the record

The owner can replace the record over the LAN: `matter.reset_onboarding`
([MIIO_LAN.md](MIIO_LAN.md)), for example with `tools/matter-onboarding.py --reset`. The new passcode, discriminator, salt and unique id are drawn under
the same entropy rule as the first record, so the request does not draw anything itself. It marks
the record and restarts the unit, and the next start replaces the record inside its entropy
bracket.

**The fabrics stay.** An earlier version of this section required the operation to remove every
fabric first, because a new passcode with the old fabrics would be incoherent. It is not
incoherent. A fabric holds its own operational credentials and is reached over CASE; the passcode
only opens a PASE session while a commissioning window is open. So a new passcode means the old
code stops working for the next commissioning, and the existing controllers are not affected.
Removing the fabrics would need the factory reset, which drops the WLAN, or the broker's joint
fabric-and-network removal, which has never run on a unit. Either one can leave a unit that is off
the network with a passcode nobody can read. Removing fabrics stays with the controllers (or the
UART `restore` factory reset). A commissioned unit still needs an explicit `keep_fabrics: true`,
so that a caller who expected the fabrics to go is told they do not.

**The request.** The unit checks, in this order:

1. `confirm` must be the current manual pairing code. Whoever calls the method has read the
   payload it destroys; a stray or replayed request has not.
2. A commissioned unit needs `keep_fabrics`.
3. The image must be confirmed. During a trial the unit may go back to the other slot, so the
   request is refused.
4. No update and no MCU job may be running.
5. A restart must be admitted (the lifecycle rules of
   [LIFECYCLE_RECOVERY.md](LIFECYCLE_RECOVERY.md)).

Only then is the mark written. The mark is `3h-renew`, a 32-bit value holding the CRC of the seal
it asks to replace. The unit reads it back, closes any open commissioning window, answers and
restarts four seconds later. If the mark cannot be written, the unit still restarts (the restart
was admitted first), keeps its record, and the answer is an error.

**The replacement at the next start.** A seal is never written over another seal (the pinned NVS
could lose a blob at one instant of its replacement before the correction of
[STORAGE_MAP.md](STORAGE_MAP.md), "A blob replacement and power loss"; the second key stays). The new seal goes under a second key, `3h-next`. The record in force is `3h-record`
when present, otherwise `3h-next`.

| Step at the start | After a power cut here, the next start finds | and does |
|---|---|---|
| Mark present and equal to the seal's CRC: draw, compute the verifier, write `3h-next`, read it back | the old seal, the mark, maybe a torn or complete candidate | uses a complete candidate, or draws again |
| Erase `3h-record` | no seal, a complete candidate | makes the candidate the record (no draw) |
| Write `3h-record` from the candidate, read it back | the new seal, maybe the candidate | erases the candidate and the mark, which no longer match a seal |
| Erase `3h-next`, then `3h-renew` | the new seal | nothing more |

At every instant exactly one complete seal is in force. The old values stay valid until the new
seal is the record, and from then on only the new ones are valid. A mark whose CRC is not the
seal's is about a seal that is gone, and is erased. A candidate without a mark is erased.
Without entropy at that start, nothing is drawn. The old record stays in force, Matter starts
with it, and the mark is tried again at every start. The tools see the same payload after the
restart and say so. `tests/factory_record_test.c` cuts the power before every write and erase of
a renewal and checks after each cut that one record is in force, holding either the old values or
the new ones, never a third set.

**Who can ask.** Like `matter.get_onboarding`, only authenticated LAN callers can ask, never the
Cloud path. The LAN token is the authority, as it is for reading the payload and for updates
([SECURITY_NOTES.md](SECURITY_NOTES.md)). A holder of the token who replaces the record without
the owner gains no access, because the payload is not in the answer: the new one is read with
`matter.get_onboarding`, which the same token already opens.

## Entropy

**When `esp_random()` is a true random source.** From the pinned ESP-IDF
(`docs/en/api-reference/system/random.rst`, `components/esp_hw_support/hw_random.c`,
`components/bootloader_support/src/bootloader_random_esp32.c`): the hardware generator returns
true random numbers while at least one of these holds, and pseudo-random numbers otherwise:

1. the radio is enabled: `esp_wifi_start()` has run, or the Bluetooth controller is enabled
   (and not asleep);
2. the SAR ADC entropy source is on: between `bootloader_random_enable()` and
   `bootloader_random_disable()`, which an application may call as long as the source is switched
   off again before it uses the radio, the ADC or I2S0;
3. the ESP-IDF second-stage bootloader is running (it uses the same source).

The generator's internal state is small: entropy collected earlier does not make later output
true random once the source is off.

**What the firmware does.** The record is needed before the Matter stack is created, and the
stack is what brings the radio up. So the record is drawn under condition 2:
`main/factory_entropy.c` is a bracket around the SAR ADC source, and it is the only place
in the record's code that reads the generator.

- `factory_entropy_open()` refuses unless Wi-Fi is uninitialised (`esp_wifi_get_mode()` returns
  `ESP_ERR_WIFI_NOT_INIT`) and the Bluetooth controller is idle, then calls
  `bootloader_random_enable()`.
- `factory_entropy_fill()` returns false, without reading the generator, outside an open bracket.
- `factory_entropy_close()` calls `bootloader_random_disable()`.
- `factory_record_start()` opens the bracket, makes the record exist, runs the caller's check
  and closes the bracket. It is the first statement of `matter_runtime_start()`, before the node,
  the Wi-Fi broker and `esp_matter::start()`.

**How an earlier or later draw is made impossible or detected.**

- By construction: `main/factory_record.c` has no source of values but `factory_entropy_fill()`
  (four calls, all in one function); a draw outside a bracket fails, and the record is then not
  created (`FACTORY_RECORD_ENTROPY`), Matter does not start, and a trial image hands the unit
  back. It cannot fall back to weak values.
- By test: `tests/factory_entropy_test.c` runs the bracket against a model of the platform that
  aborts when the generator is read while the source is off, or when the source is switched on
  beside a radio. `tests/factory_data_test.py` fails when the record's sources call any other
  generator, when the bracket is used anywhere but in the start step, or when that step is not
  the first thing the Matter start does. `tests/boot_health_test.c` asserts the order on the
  model unit: record first, radio after.
- Not covered: that the SAR ADC source of a real unit delivers the entropy the documentation
  promises, in an application, right after the manufacturer's bootloader. The call is the one
  ESP-IDF documents for this purpose and the one its own bootloader makes; it is unverified on
  hardware like everything else.

**The stack's own generator.** connectedhomeip seeds its CTR-DRBG once, at the first
cryptographic operation that needs randomness (`src/crypto/CHIPCryptoPALmbedTLS.cpp`,
`get_drbg_context()`), from mbedTLS's entropy collector, which on ESP-IDF reads the same hardware
generator. In this firmware that first operation is the verifier computation of a first start
or, when the record exists, the signature of the factory-data check: both run inside the
bracket, so the seed is drawn while the source is on. There is no path to the stack that does
not pass the record step; [SECURITY_NOTES.md](SECURITY_NOTES.md) has the one condition under
which the step would go on without the bracket. The DRBG reseeds itself from
the then-live generator after its reseed interval (mbedTLS's default of 10,000 requests, which
ESP-IDF's configuration header does not change).

## The common test attestation

Units that draw their own record cannot each have a certificate: nobody signs one for them. By
owner decision they all present **one test chain**, part of the image.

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
- **What it means.** The private key is public: it is in every copy of connectedhomeip and in
  every image of this firmware. **Any unit, and anyone with the image or the SDK, can present this
  attestation.** It identifies the firmware family ("development firmware for this vendor and
  product id"), not a unit, and it certifies nothing. A commissioner that checks attestation
  shows its warning for an uncertified device, or refuses, as its policy says; the project
  accepts that (owner decision SEC-03). **It must never be replaced by, or signed under, a
  production authority**: a production certificate with a key that is in a public image would be
  a credential anyone can use.
- **In every image.** `tools/verify-firmware.py` fails an image that does not link the five
  constants or does not contain the 32 bytes of the key: an image must present the chain it was
  verified with.
- **Fail closed.** Before Matter starts, the unit reads the three certificates through the
  provider and signs a challenge with the key. If that fails, Matter does not start; the UART
  service continues, as with any image without usable factory data.

## The onboarding payload

- QR code: version 0, vendor and product id of the image, standard commissioning flow, discovery
  capabilities Bluetooth LE and on-network (the unit advertises on both when it has a WLAN),
  discriminator and passcode of the record. Text: `MT:` and 19 base-38 characters.
- Manual pairing code: the 11-digit form (standard flow), with the upper four bits of the
  discriminator and a Verhoeff check digit.
- Encoders: `main/onboarding_payload.c`, a module of 115 lines without allocation or dependency,
  total over its inputs. The stack's own generator (`src/setup_payload`) is not linked into the
  image (it is not in the linker map), and its general form works on
  `std::string` and `std::vector`. `tests/onboarding_payload_test.c` checks the module against
  the vectors of the pinned connectedhomeip: eleven QR codes and three long manual codes from
  `src/setup_payload/tests`, the short manual codes of `TestManualCode.cpp`, and the published
  example pair of the SDK (passcode 20202021, discriminator 3840: `34970112332`).
- How the owner gets it: the LAN method `matter.get_onboarding`
  ([MIIO_LAN.md](MIIO_LAN.md)), and `tools/matter-onboarding.py` as a reference client. The
  companion application that shows the QR code is a later stage.

**Limit of this stage.** MIIO LAN needs the unit's Xiaomi identity (device id, MAC, LAN token) in
the enrollment record, and nothing writes that record yet: importing it from the manufacturer's
records is a later stage (issue #24). Until then a unit draws its record, starts Matter and
becomes commissionable, **but its payload cannot be read**: the LAN service does not start
without a token. The method and the client are tested against the firmware's dispatcher and wire
codec on the host.

## The first start

Order, on a unit that comes from the manufacturer's firmware
([BOOT_HEALTH.md](BOOT_HEALTH.md) for the trial around it):

1. `boot_health_begin()`, system storage, `boot_health_storage_ready()`: the start is counted.
2. UART to the MCU.
3. `matter_runtime_start()`:
   1. storage of the Matter roles and of the device records (`storage_map_init_matter()`);
   2. the record step, inside the entropy bracket: draw, compute the verifier, write the seal and
      the copies, then check what the stack will read and sign with the attestation key;
   3. the attestation provider is handed to esp-matter;
   4. the node, the Wi-Fi broker, the endpoints, `esp_matter::start()`: the radio comes up.
4. The main loop: health is checked once a second; the image is confirmed when Matter runs, the
   broker finished its start-up and the MCU answered a full readback.

**Time.** The record step runs before the main loop, and the 60-second deadline of the boot
health check counts the seconds of that loop. So the time the record takes **cannot make a good
image miss the deadline**, whatever it is; and it cannot get a bad image confirmed, because
confirmation still needs Matter running and the readback. Both are cases of
`tests/boot_health_test.c` (a first start with 45 seconds of record time is confirmed when it is
healthy at second 59 of the loop, and given up when it is healthy at second 61).

What the step costs, **bounded from the operations, not measured**: PBKDF2-HMAC-SHA256 with 1000
iterations for 80 bytes of output is three blocks of 1000 HMACs, about 12,000 SHA-256 compressions
(four per HMAC, counted from the algorithm, not from a profile); then one P-256 scalar
multiplication for L, one more for the
signature of the check, and thirteen NVS writes. At 160 MHz that is expected to be well under two
seconds, most of it the hash. With the specification's maximum of 100,000 iterations it would be a
hundred times the hash part, a minute or more with the task watchdog complaining; one more reason
for the minimum. The main task does not yield during the computation; the task watchdog (5 s, no
panic) would only log if the estimate were wrong by a factor of three.

**If the record cannot be made** (no bracket, storage failing, a seal that is not understood,
the check failing): Matter does not start, the image is never healthy, and a trial image gives the
unit back after three starts. A record that an image drew before it was given up stays in the
device records and is used by the next installation.

## Cost

The factory data cost 7,076 bytes of the raw image and 8 bytes of static DRAM when they were
added. The breakdown is in [SIZE_BUDGET.md](SIZE_BUDGET.md), "Factory data"; the present sizes
of both images are under "One layout" there. The record takes 33 NVS entries of the device
records, and 42 during a renewal ([STORAGE_MAP.md](STORAGE_MAP.md)). Replacing it costs the
figures under "Onboarding reset and the other slot" in [SIZE_BUDGET.md](SIZE_BUDGET.md).

## Tests

| Test | What it covers |
|---|---|
| `tests/factory_record_test.c` | Ranges; excluded passcodes drawn again; determinism under an injected generator; no draw without a bracket; power cut before each write; copies rewritten from the seal; a seal that is not understood is kept; read-back failures; a factory reset on the storage map; the start step and its order; a renewal: drawn at the start that finds the mark, the old values kept without entropy, a stale mark or candidate removed, and a power cut before every write and erase of it. The reference verifier in it (OpenSSL) reproduces the SDK's published test verifier |
| `tests/factory_entropy_test.c` | The bracket against a platform model that aborts on a read without a source |
| `tests/onboarding_payload_test.c` | The encoders against the SDK's vectors; every single-digit error and adjacent transposition changes the check digit |
| `tests/common_attestation_test.py` | The committed chain; refused variants; the file against the SDK when one is at hand |
| `tests/factory_data_test.py` | Source rules: one generator, behind the bracket; nothing of the record logged; one way out for the payload; parameters inside the specification; the instance description |
| `tests/miio_rpc_test.cpp` | The methods: LAN only, absent on the Cloud path and when the record cannot be read, nothing of it in `miIO.info`; `matter.reset_onboarding` with each refusal, the restart admitted before the mark, nothing of the record in its answer |
| `tests/matter_onboarding_client_test.py` | The reference client against the firmware's codec, replay rules and dispatcher on the loopback address: authentication, replay, stale and foreign requests, discovery; `--reset` waits for the restart and reports a start that kept the old payload |
| `tests/storage_layout_test.py` | The rules of the verifier: provider option, symbols, the bytes of the key |
| `tests/boot_health_test.c` | A first installation draws its record before the radio; faults at its writes; an image that cannot draw one |
| `tests/nvs_sizing_test.py` | The record's 33 NVS entries and the 9 of a renewal, compared with the source that writes them |

No host test covers `main/matter_factory.cpp` itself (the provider, the verifier call into the
stack, the lock around the fabric count). It needs the Matter SDK; it is compiled and linked by CI
and ran on a real 3H (2026-12-11), where Apple Home commissioned the unit.

## Unverified on hardware

On a real 3H (2026-12-11) Apple Home commissioned the unit against this record and attestation
chain, with Wi-Fi and Bluetooth running after `bootloader_random_disable()`. Not verified:

- That `bootloader_random_enable()` in the application, after the manufacturer's bootloader,
  feeds the generator as documented.
- The time of the record step.
- Which ecosystems other than Apple Home warn about this attestation chain or refuse it.
- That the discovery capabilities in the QR code match what the unit advertises in each state.
- The payload path end to end: it needs the LAN identity that a later stage imports.
- A renewal on a unit: the restart, the draw inside the bracket at that start, the closing of a
  commissioning window (`main/matter_factory.cpp` is not host-tested), and that controllers keep
  their fabrics across it as the specification says.
