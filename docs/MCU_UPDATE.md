# Updating the Mi Air Purifier 3H controller

This procedure updates the **STM32 in the 3H** (`zhimi.airpurifier.mb3`). The
ESP32 stores an image and offers it to the original STM32 bootloader over XMODEM.
For the Wi-Fi processor, use the [ESP32 OTA files](OTA.md) instead. Updating the
ESP32 alone leaves the original controller firmware in place.

## Choose and verify the 3H image

The official STM32 application for the 3H is **`app-3h.signed.slot.bin`** from
[Xiaomi-STM32-Embassy v0.9.1](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/releases/tag/v0.9.1).
Keep the original bootloader. The unsigned `app-3h.slot.bin` is an intermediate
output of the Rust packer. Files named `*.sim.bin` are emulator inputs.

The 3H ESP32 build includes the updater when `PURIFIER_PROFILE=mb3` and
`CONFIG_MCU_MIIO_EXT=y`. The Elite (`meb1`), 4 (`mb5`), 4 Pro (`vb4`) and Smartmi
(`za1`) ESP32 candidates support the UART peer in simulation and omit the physical
MCU updater. The [controller transfers](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/v0.9.1/docs/IMAGE_FORMAT.md)
in `mcu-simulator-0.9.1.zip` are for Renode only, including the Matter OTA
containers. MJSTG1 uses an Amicro controller and has no MCU
update path in this project.

Use separate download folders for the two releases. Save the signed slot and
`mcu-signing-key.pub.pem` from the STM32 release under `$STM32_DIR`. Save
`mcu-signing-key.pub.pem` from the
[ESP32 release v0.9.1](https://github.com/IoT-Liberator/Xiaomi-ESP32-Matter/releases/tag/v0.9.1)
under `$ESP32_DIR`. Set those variables to the two folder paths. From the ESP32
repository root, verify the same file against the publisher's key and the key
trusted by the 3H ESP32 build.

```sh
python3 tools/sign-mcu-image.py verify --public-key "$STM32_DIR/mcu-signing-key.pub.pem" \
  "$STM32_DIR/app-3h.signed.slot.bin"
python3 tools/sign-mcu-image.py verify --public-key "$ESP32_DIR/mcu-signing-key.pub.pem" \
  "$STM32_DIR/app-3h.signed.slot.bin"
```

Both commands must report `signature valid` with the expected version and the same
key ID. For an older or locally built ESP32 image, use the public key distributed
with **that installed build** for the second check. A lab image may trust a
different key even at the same firmware version. If verification fails, the
signed slot is incompatible with that key.

For an authenticated [LAN MCU update](MIIO_LAN.md#mcu-images), set `mcu_url`
to the URL of the signed slot and compute `file_sha256` over the complete file. The default
installation path requires a verified backup of the unit's own STM32 application
in the store. A successful transfer is followed by a separate
[check of the booted image](#after-the-transfer).

## Implementation and tests

A physical 3H completed an STM32 update and a return to the original firmware on
2026-12-11. That test predates release 0.9.0. The [end-to-end suite](../sim/e2e/README.md)
uses the [companion MCU workspace](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/BUILD_TARGETS.md)
pinned by [mcu-revision.txt](../mcu-revision.txt). Paths below starting with
`sim/renode/`, `sim/standin/` or `sim/stock-bootloader/` are in that workspace.

| Part | Source | Tested by |
|---|---|---|
| Store in `mimcu` | `main/stm32_update_store.c` | `tests/stm32_update_store_test.c`, on NOR flash that loses power inside any operation |
| Download | `main/stm32_update_fetch.cpp` | `tests/stm32_update_fetch_test.cpp`, the firmware's HTTP reader against a server on the loopback address |
| What the MCU reports after the transfer (service 91) | `main/miot_ext.c` | `tests/miot_ext_test.c`, through the MIIO engine with a scripted MCU |
| Sender to the bootloader | `main/stm32_update_sender.c` | `tests/stm32_update_sender_test.c`, a model of the bootloader |
| The two steps of the UART's owner: prepare, transfer | `main/stm32_update_link.c` | `tests/stm32_update_link_test.c`, from the store to the firmware the MCU starts; `sim/renode/tests/e2e_update.robot`, with the Rust firmware in Renode |
| Job, and the UART around those steps | `main/stm32_update_job.cpp`, `main/mcu_port.c` | [ESP32 firmware in esp-emu with Renode](../sim/e2e/e2e_emu.robot) |
| Requests | `main/xiaomi_rpc.cpp` | `tests/miio_rpc_test.cpp` |

## The store

Three slots in `mimcu`, uncompressed: the image to offer (this project's MCU firmware), the
backup of the unit's stock MCU firmware, and the backup of its EEPROM. The format and what
happens to content the manufacturer left there are in
[STORAGE_MAP.md](STORAGE_MAP.md#mcu-image-store). In short: a slot exists when its header, its
commit marker and the SHA-256 of its content agree, and a slot with an MCU image must also be a
slot image the stock bootloader would accept and start
([IMAGE_FORMAT.md](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/IMAGE_FORMAT.md)); the slot `app` must in
addition carry a signature that verifies with the key built into this image (next section).
Everything that reads a slot verifies it first, every time.

## Who made the image

The stock bootloader installs any image whose CRC is right, so the ESP32 is the last place
where an image can be told apart from another. This project's MCU firmware is therefore signed,
and the ESP32 offers only an image signed with the key its own build trusts.

**What is signed.** A block of 0x80 bytes at offset 0x008 of the slot image, in the reserved
bytes of the stock header (0x008 to 0x1FF), which the stock bootloader's CRC covers and nothing
reads ([IMAGE_FORMAT.md](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/IMAGE_FORMAT.md)):

| Offset in the block | Content |
|---|---|
| 0x00 | `MSIG`, format 1 (16 bits), kind 1 (`app`), algorithm 1 |
| 0x08 | version: major, minor, patch (16 bits each), a zero half-word; 0x10 build (32 bits) |
| 0x14 | length of the whole slot image |
| 0x18 | key id: the first 8 bytes of the SHA-256 of the public key |
| 0x20 | SHA-256 of the image from 0x200 (the vector table) to its end |
| 0x40 | signature: r and s, 32 bytes each, big-endian |

The signature is ECDSA over P-256 of the SHA-256 of the first 0x40 bytes of the block. The bytes
from 0x088 to 0x1FF must be 0xFF. The kind, the version, the length and every byte of the code
are thus under the signature, and the slot CRC is a function of the rest: no byte of a signed
image can change without the image being refused. The format is defined in
`main/stm32_update_store.h`; the stock bootloader is not affected, because it checks the CRC
over these bytes as over any others, and the packer leaves them 0xFF
(`cargo xtask pack`) so that the signing tool can tell a packed image from a signed one.

**Where it is checked.** In the store, from flash, at every verification of the slot `app`: when
a download is committed, when the slot is reported, and when it is offered. The download also
checks the signature of the block in the first 1024 bytes, before the store is touched: an
image that is not signed with our key ends with `result` 13 and the stored image stays. An image
that was stored and no longer verifies (another key in a later ESP32 image, flash that changed)
is not offered: `result` 7, and nothing is sent to the MCU. `tests/stm32_update_store_test.c`
covers a good signature, every bit of r and s, another key, a block cut short, no block, a
changed version, changed code behind a valid signature, a reserved byte, a key that is not a
point of the curve, and an unsigned image written to flash past the store's checks;
`sim/renode/tests/e2e_update.robot` shows an image signed with another key refused before the
MCU is sent anything.

### Which key the ESP32 trusts

The 3H ESP32 build embeds one 65-byte P-256 public point as
`stm32_update_signing_key`. The build generates the C array from a PEM file
using `tools/sign-mcu-image.py c-source`. It needs only the public half of the
MCU signing key.

- **Public release.** The MCU signing key signs the packed 3H slot in the STM32
  release process. The [ESP32 release workflow](../.github/workflows/release.yml)
  passes the corresponding public key to `tools/build-firmware.sh` through
  `MCU_SIGNING_PUBKEY` and publishes it as `mcu-signing-key.pub.pem`. The ESP32
  OTA signing key separately signs the Wi-Fi processor's applications.
- **Development and simulation.** CI and the end-to-end simulator use temporary
  keys. A successful simulation verifies that run's images and signing identity.
- **Local builds.** A developer can select a different MCU public key at build
  time. Keep that build's public key with its verification report. The
  [build guide](BUILDING.md#the-image-and-its-mcu-key) describes local signing.
  Changing the trusted MCU key in an ESP32 update makes previously stored slot
  images signed by the old key fail verification.

**The algorithm**, and why not ed25519 as issue #37 first asked: [DECISIONS.md](DECISIONS.md), "2026-12-02: MCU images are signed with ECDSA P-256".

**The stock backup** is read from the unit itself and cannot carry our signature. Its trust is
what it was: the SHA-256 named by the holder of the LAN token when it was stored, checked again
at every use. No block is looked for in it, and `Begin` carries a zero version and signature
for it.

## Delivery

The update request with `mcu_url`, from an authenticated LAN caller that hosts the image itself; the
parameters are in [MIIO_LAN.md](MIIO_LAN.md#mcu-images). The download:

1. If the slot already holds content with the digest of the request, nothing is fetched or
   written. A stored backup is not replaced by different content unless the request says
   `replace`.
2. The HTTP reader of the application's own LAN update is used, with a deadline of 120 s for the
   whole body and its 5 s inactivity bound. The length the server announces must be one the slot
   takes: 0x1001 to 0x34000 bytes for an MCU image, exactly 0x2000 for the EEPROM.
3. The first 1024 bytes are checked before the store is touched: the slot header must name
   exactly the announced length and a CRC that is not zero, the stack pointer must lie in RAM
   and the reset vector inside the image. A page of text, a truncated file or an image with
   bytes appended ends here, and the stored image stays.
4. The slot is erased, header first, and the body is written in chunks of 1024 bytes with a
   running SHA-256. For the time of the download one heap block of 3.1 KB holds the reader with
   its 2 KB buffer and the chunk; there is no static buffer. The job itself is 0.5 KB of heap
   and a task with a stack of 8 KB, both freed at its end.
   On a unit whose `mimcu` this store has never written, the one-time erase of the whole
   partition happens here, inside the same 120 s; if it takes longer than they leave, the
   download fails once and its repetition finds the partition erased.
5. The slot is committed only if all of this holds: the announced number of bytes arrived; the
   running digest is the digest of the request; the content read back from flash has that digest
   too; and, for an MCU image, the CRC of the slot header is the CRC of the content (the header
   and its CRC: [IMAGE_FORMAT.md](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/IMAGE_FORMAT.md)). Otherwise
   the slot stays absent and the download can be repeated.

The digest in the request is what ties the download to the request: it comes from the holder
of the unit's LAN token, over the authenticated and encrypted MIIO packet, while the body comes
over plain HTTP. For this project's firmware the signature says in addition who made it (the
section above); for the stock backup the digest is all there is. The stock bootloader checks a
CRC only, so nothing after this point can tell a wrong image from a right one.

Progress and outcome are reported the way the application's own LAN update reports them:
`miIO.get_ota_state` (`downloading`, `installing`, `failed`, `idle`) and
`miIO.get_ota_progress`. `mcu.get_update` adds the reason of a failure and what is stored.

## Offering an image to the MCU

`install: 1` in the request, or `mcu.install` for an image that is already stored. One job at a
time: it holds the maintenance lease that the application's own updates hold, so neither runs
beside the other, and lifecycle actions are refused meanwhile.

1. **Verify, from flash, now.** The image must verify in the store. This project's firmware is
   offered only while the backup of the stock firmware verifies as well, unless the request says
   `without_backup`: the stock bootloader keeps no second image, so the way back is that backup
   ([STOCK_BOOTLOADER.md](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/STOCK_BOOTLOADER.md) section 8, item 4).
2. **Let a request in flight finish**, for at most 15 s. A link that is still unhealthy after
   that does not stop the update: an MCU that waits in its bootloader is such a link, and the
   update is its way out.
3. **Get the MCU into its bootloader.** Nothing is sent ahead: every MCU is on MIIO, the stock
   firmware, this project's firmware and an MCU already in its bootloader alike, and each polls
   ([MIIO_EXTENSIONS.md](MIIO_EXTENSIONS.md) section 7). There is no hand-over protocol of this
   project's own (decision of 2026-12-09).
4. **Offer.** From here the UART belongs to the sender; the MIIO engine sees no byte. The sender answers the next `get_down` with `down update_fw` and waits for a
   line that starts with `result` followed by the block request `C`. A `get_down` that arrives
   instead is answered with the offer again, three offers in all: the peer that took the offer
   may have restarted into its bootloader, which polls anew. Without a poll in 5 s, or without a
   block request in 15 s after an offer, the job ends and nothing else was sent.
5. **Send.** XMODEM-CRC, 128-byte blocks with `SOH`, never `STX`; the last block is padded with
   0x1A. The next block is sent only on `ACK`. `NAK` and 3 s of silence repeat the block, eight
   times at most; then two `CAN` and the job ends. `CAN` from the receiver ends it at once.
   After the last block `EOT`, repeated in the same way until its `ACK`. The whole transfer is
   bounded to 180 s; an image of 0x34000 bytes is 1664 blocks, 19 s of line time at
   115200 baud before the receiver's answers.
6. **Give the UART back.** After an acknowledged `EOT` the bootloader resets, so the MIIO engine
   is told that the MCU restarted; otherwise that bytes were lost, and service 91 is probed
   again all the same. Both start from a fresh readback. The MCU's new firmware starts on MIIO; the ESP32 probes it with a read of 91:1
   after its `model` line (MIIO_EXTENSIONS.md section 2).

An MCU that restarts around the hand-over (a power cut, found by the STM32 side's e2e test)
announces itself with `model`, `ble_config set` and `mcu_version`, each repeated until answered,
and polls only after. The MIIO engine answers them, and `model` makes service 91 forget its
armed state and version until it probes again. The UART goes to the sender only once the MCU
has polled after its last identity line (`diagnostics.peer_starting`), or after 15 s
(`main/mcu_port.c`). The job also waits up to 5 s for that poll before it asks
(`stm32_update_link_peer_ready()`). Should the MCU restart after the hand-over, the sender
answers what a running application sends unprompted as the MIIO engine would: `ok` to the three
identity lines, to `properties_changed` and `event_occured`, `updating` to `net`, `0` to
`time`. It sends nothing to anything else, so a peer that might be a receiver gets no stray
bytes. An identity line seen by the sender counts as a restart: the MIIO engine and service 91
start over. Host tests: `mcu_restarts_and_announces()` (the exact model, ble_config set,
mcu_version sequence; it fails without the answers, because the sender stops with no poll) and
`lines_are_answered()` in `tests/stm32_update_sender_test.c`, and `handshake()` in
`tests/miot_uart_parser_test.c`.

After a transfer that started and did not finish, the bootloader is still inside the session it
opened, and a second transfer in the same session is written behind the first and cannot
validate (STOCK_BOOTLOADER.md section 6). The firmware therefore refuses a new offer for 90 s:
the receiver gives up after 16 s and its window closes after about 20 s, neither measured on a
unit.

## How far the update handshake is specified

Implemented, each rule from STOCK_BOOTLOADER.md, which measured the unmodified bootloader in an
emulator (its tests are in `sim/stock-bootloader`):

| Rule | Section |
|---|---|
| The bootloader polls with `get_down` and takes a reply whose second word starts with `update_fw` | 5 |
| It answers with a 14-byte `result` line, erases its staging slot and asks for the first block | 5, 6 |
| XMODEM-CRC, 128-byte blocks, 8-bit block numbers that wrap; a repeated block is acknowledged and not written again | 6 |
| Never `STX`; one transfer per session; no reliance on the receiver's retry limits | 6, 8 |
| An image is installed at the next start if it is CRC-valid and differs from the running one, with or without `EOT` | 4.2, 6 |

**Not specified, and therefore not relied on:**

- **How the stock application enters its bootloader.** The application takes the keyword
  `update_fw` from the reply to its own `get_down` poll, erases the flag sector, writes the
  flag, waits 200 ms and resets, without sending anything (STOCK_BOOTLOADER.md, section 4.1 and
  question Q1). The `result` line is the bootloader's, after that reset. The sender therefore
  offers in answer to every poll, does not wait for a reply to the first offer, and requires
  the bootloader's own handshake before it sends an image: the first offer is taken by the
  application, the next by the bootloader. Not known: whether the application refuses the
  offer in some states (fan running, door open) and how long the reset takes. If the
  application does not react, three offers go unanswered by a block request and the job ends
  with `result` 10: nothing was erased, and the MCU runs as before. The offer and the hand-over
  worked on a real 3H (2026-12-11); the two unknowns above are not recorded.
- **Whether a line end follows the `result` line.** The sender takes both. (The emulator's host
  script recognises the line by its carriage return, so the measured bootloader sends one.)
- **The real timing** of the window, of the erase before the first block request and of the
  receiver's waits (Q2), and whether the bootloader takes a reply that arrives late or in
  pieces (Q7). The sender's bounds are generous guesses in one direction only: too short a
  bound ends a job that would have worked, and never sends anything it should not.
- **Torn flash operations in the STM32** (Q6): what the bootloader does after a power cut inside
  an erase or a program is not modelled anywhere.

### After the transfer

`result` 0 of an install means "the bootloader acknowledged the end of the transfer", nothing
more: what the MCU then starts is watched separately, for up to
60 s after the maintenance lease is given back, while the job stays `installing`, and reported
as `boot` by `mcu.get_update` ([MIIO_LAN.md](MIIO_LAN.md)). Transferred, booted, the expected
image and operational are told apart:

- this project's firmware is CONFIRMED (4) only when, after the transfer, it answers the probe
  of 91:1 (armed) and reports in 91:4 the length and the slot-header CRC of the image sent and in
  91:5 its signed version (`M.m.p+bbbbbbbb`). Another length, CRC or version is MISMATCH (5).
  Armed, with the report not read yet, is OBSERVED (3). An install of this project's firmware
  after which the MCU answers the probe as the stock firmware does is MISMATCH (5);
- the stock firmware reports no image. The way back shows at best OBSERVED (3): the probe of
  91:1 was answered with an error, or the MIIO engine read the MCU's state. An MCU that is armed
  after the way back is this project's firmware still running: MISMATCH (5), whatever version
  it reports;
- nothing heard in 60 s is NOT_SEEN (2).

The watch only reads: it reads service 91 and nothing else, and a MISMATCH is reported, not
repaired (step 7). `stm32_update_link_observe()` in `main/stm32_update_link.c`; host-tested with
a model of the MCU's restart in `tests/stm32_update_link_test.c`.

### The EEPROM on the way back

The EEPROM backup is stored and verified; nothing restores it (issue #38), and nothing about the
EEPROM is asked of the MCU before the way back any more. Until 2026-12-09 the way back from this
project's firmware compared the MCU's EEPROM with the backup over the earlier binary link and
stopped with
`result` 14 unless the request said `without_backup`. On 2026-12-05 the owner lifted every
EEPROM gate of the update process, and that link is gone: the way back is an `update_fw` push
like any other ([MIIO_EXTENSIONS.md](MIIO_EXTENSIONS.md) section 7). `without_backup` is still accepted and no longer
required for the way back; for this project's firmware it keeps its meaning (offer it although
no verified backup of the stock firmware is stored, step 1). `result` 14 is not produced any
more. Nothing is restored, blindly or otherwise: the backup's counters are older than the
current ones, and writing them back would undo the filter use. Why no restore exists:
[DECISIONS.md](DECISIONS.md), "Restoring the EEPROM on the way back".

## The stock firmware's sender

Issue #25. The stock ESP32 firmware updates the MCU with its own XMODEM sender. Its rules, beside
this firmware's (step 5 of "Offering an image to the MCU"):

| | Stock sender | This firmware |
|---|---|---|
| Blocks | 128 bytes with `SOH`, or 1024 with `STX`; checksum or CRC-16 | 128 bytes with `SOH`, CRC-16 only |
| What counts as an answer | the first byte after the block, the receiver's input discarded before each send | the first `ACK`, `NAK` or `CAN`; any other byte is ignored |
| Wait for the answer to a block | 1 s | 3 s |
| Repeats | any other byte or silence: the block again | `NAK` or silence: the block again |
| Sends of one block | 25, then three `CAN` | 9 (the first and eight repeats), then two `CAN` |
| `CAN` from the receiver | ends the transfer only if a second `CAN` follows within 1 s; the sender then answers `ACK` | one `CAN` ends it |
| Last block | the image, one `0x1A`, then `0xFF` to the end of the block | `0x1A` to the end of the block |
| Image that ends on a block boundary | one more block: `0x1A`, then `0xFF` | no more block |
| `EOT` | 10 times at most, 2 s for its `ACK` each | repeated like a block, 3 s each |

The bootloader validates the image by its CRC over the length in its header, so the padding and
the extra block lie outside what it checks. Each difference lies on the side of fewer bytes and
longer waits. None makes this sender depend on the receiver's retry limits. The sender is left as
it is. Taking the stock values (1 s, 25 sends, the second `CAN`) is a change for the bench, where
the receiver's real timing (Q2) can be seen.

### The stock firmware's offer

The stock firmware stages an MCU image it is given into `mimcu`: a header with
the magic `UFLX`, the length as a 32-bit little-endian word at offset 4, the image from offset 8,
and a CRC over the image. The MCU's `update_me` makes it read `mimcu` again and answer `ok` for a
valid image, `error` otherwise. With a valid image staged and no other command waiting, it
answers `get_down` with `down update_fw` and waits **6 s** for the line `result "ready"`, which is
the 14-byte line the bootloader sends (STOCK_BOOTLOADER.md, section 5); without it the update
ends with the error -9999 (`user_ack_timeout`). On `ready` it answers `ok`, reports the state
installing at 0 %, and sends the image with XMODEM-CRC in 128-byte blocks, reporting the share
of blocks sent; the end is the state installed at 100 %, a failure the error -33005
(`install_error`), which clears the staged image. The errors it reports to the Cloud are -9999
and -33001 to -33099.

This sender offers again on every poll and waits up to 15 s for the first block request after an
offer (step 4 above): the stock firmware's 6 s, counted from the offer to the `result` line,
fits inside it. Its result codes are its own (`mcu.get_update`); nothing of this firmware
reports an MCU update to the Cloud.

## Failures, and how each is repaired without a cable

The ESP32 keeps running in every row: the job is a task of its own, every wait is bounded, and
the store and the UART are given back at its end.

| What happens | ESP32 afterwards | MCU afterwards | Repair |
|---|---|---|---|
| Download fails, or its content is wrong | slot absent or as it was | untouched | repeat the request |
| This project's firmware is not signed with the key of this image | slot as it was, `result` 13 | untouched | use an image signed for this firmware |
| Power fails while the store is written | slot absent, or one of the two complete contents; other slots as they were | untouched | repeat the request |
| No stored image verifies, or no backup beside it | job ends, `result` 7 | untouched | store what is missing |
| MCU does not take the offer | job ends, `result` 10 | runs as before | none known for a stock application that ignores the offer |
| Transfer breaks off: noise beyond the retries, ESP32 restart, ESP32 power cut | job ends with `result` 11, or is gone with the restart | bootloader gives up, closes its window, starts the old firmware | repeat after 90 s |
| MCU loses power during the transfer | sender runs out of retries, `result` 11 | window reopens (its flag is still set), closes, old firmware starts | repeat |
| `EOT` not acknowledged | `result` 12 | every block is in: the new firmware is installed at the next start of the MCU | read the MCU's version; repeat if it is the old one |
| The new firmware is installed and does not work | link unhealthy | this project's firmware returns to the bootloader's window after failed starts ([BOOT_ATTEMPT.md](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/BOOT_ATTEMPT.md)); a stock image that does not work has no such stage | `mcu.install` while the window is open: the sender answers its poll |

The last row is the limit of the whole scheme: the stock bootloader installs any image whose
CRC is right. An image is offered only if the holder of the LAN token named its digest, and
this project's firmware only with our signature and with the stock backup beside it.

## The way back

`mcu.install` with `image: stock` offers the stored backup in the same way, hand-over
included, with `Begin.kind = Stock`. The backup is a slot image as it is in the MCU's primary
slot: the 0x200-byte header with CRC and length, then the vector table and the code, the length
taken from the header ([IMAGE_FORMAT.md](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/IMAGE_FORMAT.md)). There is no trailer:
the header carries the only integrity field the stock bootloader checks. It is imported like any MCU image, with `mcu_kind: stock` and its
SHA-256. Reading it out of a unit is a hardware step and is not part of this firmware; this
repository contains no stock image and no part of one. The EEPROM backup is the raw 8192 bytes
of the FT24C64A, imported with `mcu_kind: eeprom`. The way back does not write it to the
EEPROM (see above).

## Limits of hardware testing

- The real 3H update on 2026-12-11 demonstrated entry into the stock bootloader.
  The timing of each step and the states in which the stock application accepts
  `update_fw` remain unmeasured.
- The signature check on the ESP32 itself: the mbedTLS code path is built and linked by CI, and
  the host tests run the same rules with OpenSSL; neither its time on the chip (one P-256
  verification per check of the slot `app`) nor its stack has been measured on a unit.
- That writing `mimcu` and leaving the manufacturer's leftover content erased is harmless if the
  unit returns to the stock ESP32 firmware.
- What erasing and writing `mimcu` does to the MCU link while a download runs. A flash erase
  stops everything that does not run from RAM, as it does during the application's own update;
  bytes from the MCU can be lost meanwhile, which the link treats as lost bytes and recovers
  from by a new readback. During the transfer to the MCU the flash is only read.
- The job in `main/stm32_update_job.cpp` and the UART driver in `main/mcu_port.c`
  ran on a 3H in December 2026. Host tests exercise their dependencies. The
  [esp-emu suite](../sim/e2e/e2e_emu.robot) exercises the ESP32 firmware with a
  simulated peer.
- The behaviour of the Rust MCU firmware at `Begin` and `Finish` is tested in its own
  simulation (`sim/renode/tests/update.robot`) and, since issue #49, against this sender and
  hand-over: `sim/renode/tests/e2e_update.robot` runs both directions, two power cuts of the
  MCU and a restart of the ESP32 with the Rust firmware in Renode and a stand-in for the bootloader
  ([END_TO_END_SIMULATION.md](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/END_TO_END_SIMULATION.md)). The
  bootloader and the stock application there are stand-ins, so the rows above stand.
