# Updating purifier controller firmware

The [ESP32 0.9.2 release](OTA.md#092-downloads) paired with STM32 0.9.1 on
the 3H. That ESP32 update left the attached controller firmware in place.
ESP32 0.9.4 targets [STM32 0.9.4](../mcu-release.txt) and can
[install a controller update automatically](#by-itself)
on any of the five purifiers, without a backup. Preserve the original
controller application separately before upgrading.

If an experimental MCU already reports 0.9.4 with a different build suffix,
automatic installation skips it. To change builds, use the signed application
for that model and follow the [manual LAN procedure](MIIO_LAN.md#mcu-images).
Verify the complete build identifier after installation. The package named
`mcu-simulator-0.9.1.zip` contains historical simulator inputs only.

The manual example below uses the **3H** (`zhimi.airpurifier.mb3`). It
sends the image over XMODEM to the original STM32 bootloader. Consult
the model-specific transfer and recovery sections for the [4, 4 Pro and Smartmi](#the-4-4-pro-and-smartmi-controllers)
and the [Elite](#the-elite-controller).

## Choose and verify the 3H image

For the historical release pair, use the signed 3H application **`app-3h.signed.slot.bin`** from
[Xiaomi-STM32-Embassy v0.9.1](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/releases/tag/v0.9.1).
Keep the original bootloader. The unsigned `app-3h.slot.bin` is an intermediate
output of the Rust packer. Files named `*.sim.bin` are emulator inputs.

Every ESP32 build with `CONFIG_MCU_MIIO_EXT=y` includes the updater. The 4
(`mb5`), 4 Pro (`vb4`) and Smartmi (`za1`) take
[files of their own](#the-4-4-pro-and-smartmi-controllers), and so does the
[Elite](#the-elite-controller) (`meb1`). The [controller transfers](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/v0.9.1/docs/IMAGE_FORMAT.md)
in `mcu-simulator-0.9.1.zip` are for the simulator only, including the Matter OTA
containers. MJSTG1 uses an Amicro controller and has no MCU update path
in this project.

Use separate download folders for the two releases. Save the signed slot and
`mcu-signing-key.pub.pem` from the STM32 release under `$STM32_DIR`. Save
`mcu-signing-key.pub.pem` from the
[ESP32 release v0.9.2](https://github.com/IoT-Liberator/Xiaomi-ESP32-Matter/releases/tag/v0.9.2)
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

## Install over the local network

Use the [authenticated miIO LAN interface](MIIO_LAN.md#mcu-images) on the
3H. The caller hosts the file on its own LAN address and supplies the
SHA-256 of the entire file. The updater runs locally. Xiaomi Cloud and
the standard Matter OTA Requestor do not install this STM32 image.

1. Check `mcu.get_update`. When idle, `app`, `stock` and `eeprom` are the
   verified file sizes in bytes. Zero means no verified record for that
   slot. Keep an independent copy of the unit's original STM32 application.
2. To store that backup, use `miIO.ota` with `mcu_kind` set to `stock`,
   `install` set to `0`, and the backup's `mcu_url` and `file_sha256`.
   The ESP32 does not read the original application out of the STM32.
3. For the project image use `mcu_kind` set to `app`, the signed slot's URL
   and its SHA-256. Set `install` to `1` to transfer after storage or to `0`
   to store only. To transfer an already stored image use `mcu.install`
   with `{"image":"app"}`.
4. An `["ok"]` response means the job started. Follow `miIO.get_ota_state`
   and `miIO.get_ota_progress`, then inspect both `result` and `boot` in
   `mcu.get_update`. For the project image, look for **`result=0` and
   `boot=4`** after the job finishes. Check live power, mode and sensor
   reports separately.

The default manual install requires a verified `stock` record alongside `app`.
The explicit `without_backup` option allows a project image without that
record. The STM32 bootloader has no previous-application rollback slot.
Without a backup the ESP32 cannot offer the original application for recovery.

## The store

The [MCU image store](STORAGE_MAP.md#mcu-image-store) uses the ESP32's
`mimcu` partition. Its first write initializes the partition and erases
any previous contents there. Ordinary ESP32 startup leaves the partition
alone. The three stored objects have different roles.

| Kind | Accepted file | Use |
| --- | --- | --- |
| `app` | Signed 3H slot, `0x1001`–`0x34000` bytes | Install the project STM32 firmware |
| `stock` | The unit's original 3H slot in the same size range | Restore that STM32 application |
| `eeprom` | Exactly 8,192 bytes from the external EEPROM | Keep a verified backup, with no installation path |

A matching stored digest avoids another download. Replacing a different
`stock` or `eeprom` backup requires `replace`. The [download worker](../main/stm32_update_fetch.cpp)
checks the HTTP length, reads the first 1,024 bytes and validates an image's
header, initial stack pointer and reset vector before opening its slot for
writing. The download has a 120 s total deadline.

The [store](../main/stm32_update_store.c) checks the incoming SHA-256,
reads the content back and verifies the stored digest and image CRC before
writing the commit marker. If writing stops partway through, the affected
record can be absent. A later install verifies the record again from flash.

## Who made the image

The ESP32 verifies the project's signature before accepting an `app` image.
The [3H slot format](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/v0.9.1/docs/IMAGE_FORMAT.md#3h-primary-slot)
defines the CRC, length and vector table. The original controller bootloader
checks the slot CRC. The ESP32 separately checks the publisher and the
digest of the payload.

The `MSIG` block occupies 128 bytes starting at slot offset `0x008`.
Offsets below are relative to the block. The remaining bytes before the
vector table at `0x200` stay erased (`0xFF`).

| Offset | Contents |
| --- | --- |
| `0x00` | `MSIG`, format 1, application kind 1 and algorithm 1 |
| `0x08` | Major, minor and patch as 16-bit integers, a reserved half-word, then a 32-bit build |
| `0x14` | Length of the complete slot image |
| `0x18` | First eight bytes of the SHA-256 of the public key |
| `0x20` | SHA-256 of the payload from slot offset `0x200` to the end |
| `0x40` | ECDSA P-256 signature over the SHA-256 of the first 64 block bytes, with big-endian `r` and `s` of 32 bytes each |

### Which key the ESP32 trusts

The image embeds the public point from `MCU_SIGNING_PUBKEY`. The
[release workflow](../.github/workflows/release.yml) distributes it as
`mcu-signing-key.pub.pem`. This key is independent of the ESP32 OTA key.
A [local build](BUILDING.md) can trust a different MCU key. After changing
keys, a stored `app` signed only by the previous key fails verification.

The original `stock` application has no project signature. Its provenance
depends on the owner's per-device backup. The digest supplied in the
authenticated request binds the HTTP transfer to that file. No proprietary
controller image is included in the repository.

## Offering an image to the MCU

The [job](../main/stm32_update_job.cpp) shares the maintenance lock with
ESP32 updates. It waits up to 15 s for pending requests and up to 5 s for
a restarting controller's first poll before requesting the UART. An MCU
already waiting in its bootloader can accept an offer even when ordinary
MIIO readback is unavailable.

1. The [sender](../main/stm32_update_sender.c) answers `get_down` with
   `down update_fw`. The MCU can restart and poll again during the
   [controller handoff](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/v0.9.1/docs/UPDATE_ENTRY.md).
   The sender can offer up to three times. It waits for the bootloader's
   `result` and first `C` block request before sending image bytes.
2. XMODEM-CRC carries 128-byte `SOH` blocks. The last block is padded with
   `0x1A`. Each `ACK` advances the transfer. A `NAK` or 3 s of silence
   repeats the block, up to eight retries. The same retry policy applies
   to `EOT`. A receiver `CAN` cancels the transfer.
3. The sender allows 5 s for a poll, 15 s from an offer to the first block
   request and 180 s overall. The [port](../main/mcu_port.c) returns UART
   ownership to the normal [MIIO engine](MIOT_PROTOCOL.md) after transfer.
   The ESP32 releases the maintenance lock before observing startup.

### After the transfer

During installation, `mcu.get_update` reports at most 99% until the MCU
acknowledges `EOT`. The [install job](../main/stm32_update_job.cpp)
then sets 100% even when both final acknowledgements arrive between two
progress samples. Download progress is separate. A completed transfer can
still be followed by a failed boot. The [host regression](../tests/stm32_update_job_test.cpp)
covers both acknowledgement timings, a different boot image, refusal,
cancellation and a missing final acknowledgement.

Read `state`, `progress`, `result` and `boot` together. While `state` is `installing`, `result`
can still be the previous job's result. The ESP32 publishes the new
result when the job ends. A normal completed transfer with `result=0`
received the final acknowledgement. The [boot observer](../main/stm32_update_link.c)
can keep the job in `installing` for up to 60 seconds per attempt.
Use `boot` to determine what the ESP32 observed.

On 4, 4 Pro and Smartmi, [restart recovery](#the-4-4-pro-and-smartmi-controllers)
can settle an interrupted job from a running application's response.
This path sends no new image and can finish with `result=0` without
a new `EOT` or a new 100% transfer reading.

| `boot` | Interpretation |
| ---: | --- |
| 0 | No completed transfer for this installation |
| 1 | Waiting for the MCU |
| 2 | No startup observed within 60 s |
| 3 | A controller responded, but the expected image could not be confirmed. This is the strongest result available for stock firmware. |
| 4 | The project MCU passed the model-specific checks below |
| 5 | The reported image differs, the extension probe failed after a project install, or the project firmware still answers after a stock restore |

For `boot=4`, all five models require an armed service 91 session
and a nonempty version in `91:5`. The ESP32 compares this version with
the expected signed version, including the build number, when available.
Only 3H also requires matching image length and CRC through `91:4`.
The [service 91 report](MIIO_EXTENSIONS.md#7-firmware-update-of-the-mcu)
contains stored metadata. The ESP32 does not independently read the
running STM32 flash. The boot observer reports a mismatch to the caller.

## The way back

Use `mcu.install` with `{"image":"stock"}` to send the verified local
backup through the same sender. This restores the STM32 application and
leaves the ESP32 firmware in place. A stock MCU cannot report an image
digest. Check for `boot=3` and normal MIIO operation after the observation
window. `boot=5` indicates a mismatch.

### The EEPROM on the way back

The ESP32 stores and verifies the EEPROM backup independently. The restore
path neither compares it with the current EEPROM nor writes it to the MCU.
A stock application restore requires no EEPROM backup. The `without_backup`
option controls the forward installation of `app`.

## Interpreting failures

| `result` | What to check |
| --- | --- |
| 1, 8 | Another operation owns the link, or the 90 s wait after an interrupted transfer is active. |
| 2–5 | HTTP delivery, declared size, header, flash write or digest verification. Recheck the stored sizes before retrying. |
| 6, 7 | A different backup already exists, or a required image or backup is absent or invalid. |
| 9, 10 | Handoff was refused or the bootloader never requested a block. Check MCU polling and the link. |
| 11, 12 | Transfer was interrupted or the final acknowledgement was lost. Check which firmware starts before another offer. |
| 13 | The project image failed the signature check. Verify the signed slot against the installed ESP32's MCU key. |

A timeout after the final block leaves the outcome uncertain. If the MCU
stops answering normal commands, recovery over UART depends on the
[bootloader update window](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/v0.9.1/docs/BOOT_ATTEMPT.md).
The ESP32 cannot guarantee recovery after interrupted writes to MCU flash.

## Implementation and tests

The [store](../tests/stm32_update_store_test.c), [download](../tests/stm32_update_fetch_test.cpp),
[sender](../tests/stm32_update_sender_test.c) and [handoff](../tests/stm32_update_link_test.c)
have host tests. The [end-to-end harness](../sim/cortexsim/README.md) connects
the sender to a simulated controller and bootloader. A physical 3H completed
an STM32 update and return to stock before release 0.9.0. That result
predates the ESP32 0.9.2 and STM32 0.9.1 pair. See [validation](VALIDATION.md)
for test scope.

## By itself

The current ESP32 development build targets the controller version in
[mcu-release.txt](../mcu-release.txt). [Automatic installation](../main/mcu_auto.c)
can start after at least 60 seconds of eligibility. The ESP32 needs a
Wi-Fi address, a recognized original controller or an older project version,
and no pairing, trial verification or other active update.

1. If the matching image is absent from the store, the ESP32 fetches `http://ota.iot-liberator.org/stm32/v<version>/<model>.signed.bin`
   into the slot `app`. `<model>` is `mb3`, `meb1`, `mb5`, `vb4` or `za1`. The
   server passes on the files of the
   [controller releases](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/releases).
2. It installs the signed file with `without_backup` enabled. The purifier stands still during
   the transfer, about one minute.

The connection is plain HTTP. What counts is the file: the signature must verify
with the key inside the application, the product kind must be the one of this
purifier, and the version exactly the one wanted. Anything else is dropped before
the store is touched.

**The original firmware is not kept.** The ESP32 cannot read it out of the
controller, and here it does not ask for a backup. If you want the way back,
[store the original file](#install-over-the-local-network) first.

| Situation | What happens |
| --- | --- |
| The same or a newer version runs | Nothing |
| No network, no file for this model, or the wrong file | No installation. With a network address, a failed automatic fetch leaves the state idle and records its result. Next fetch after half an hour, then once a day |
| The controller does not take the file | Three tries, half an hour apart, counted across restarts. Then no more for this version |
| A pairing, an update or a trial image | It waits |
| You installed a controller image over the LAN | It stays, also an older one or the original, until an application wants another version |

This part has run in simulation only: beside the original controller firmware of
all five models, with models of the original bootloaders. On the Elite the
simulation ends where its application has taken the whole file.

## The 4, 4 Pro and Smartmi controllers

These three use the same LAN methods, store and signing key. **This updater has not
run on a real unit of any of them, and an update that fails can leave the
appliance without controller firmware.** On a 4 Pro the original ESP32 firmware
has sent files of this format to the same bootloader. For 4 and Smartmi the format
comes from original files, and the bootloader's part was never seen.

**The file.** An original transfer file is the padded application, its 8-bit sum
and XOR, and a CRC over all of that.

| Product | Selector | Bytes | Kind |
| --- | --- | ---: | ---: |
| 4 | `mb5` | 227,330 | 3 |
| 4 Pro | `vb4` | 227,330 | 4 |
| Smartmi | `za1` | 236,695 | 5 |

Sign it with

```sh
python3 tools/sign-mcu-image.py sign --product vb4 --key mcu-bench.pem \
  --version 0.9.3 vb4.bin vb4.signed.bin
```

The result has the 512-byte signed header of the 3H in front of the complete
file, with the kind of the product. The original firmware is stored as it is,
with `mcu_kind` set to `stock`. The ESP32 checks the header, the signature and
all three checks of the file before the first offer.

**The wrong model.** Files for 4 and 4 Pro have the same length, address and
checks. The signing tool takes a file only when the board name inside it matches
`--product`, and the ESP32 takes a signed file only with its own kind. An
original file must name the appliance's model, such as `zhimi.airp.mb5`.

**The transfer.** The bootloader gets the file without its last four bytes,
in 1,776 XMODEM blocks, or 1,850 on the Smartmi. The ESP32 answers `result "ready"` with `ok`, and
fills the last block with one `0x1A` and then `0xFF`, as the original ESP32
firmware does. After the transfer the application is confirmed by its version
in 91:5.

**No second copy.** The bootloader writes over the application. A transfer
that breaks leaves the controller without one, and the panel and fan stay off
until a transfer completes. The ESP32 therefore records the update before the
offer and repeats it, up to 20 times. After a restart it takes the update up
again, unless the controller answers as a running application. In that case it
sends nothing, and reports the result from the version that runs. If the state
stays `installing` for more than ten minutes, unplug the appliance for ten
seconds. The ESP32 offers the image again within the first seconds.

The behavior of the original bootloader after a broken transfer is not known.
The tests cover both possibilities with a model of it. Keep the appliance
plugged in during an update.

## The Elite controller

**This has not run on a real unit.** In the Elite the running application takes
the file, checks it, leaves a mark and restarts. What its bootloader does then
has not been seen.

The file is the CRC-32 and the length of the application, the application, and
a CRC-32 over all of that, at most 229,388 bytes. Sign it with `--product meb1`.
The product kind is 2. An original file must name `zhimi.airp.meb1`.

After the offer the controller erases for up to about four seconds without
listening. It then says `result "ready"`, gets `ok`, and receives the whole
file. A transfer that breaks leaves the application from before, which starts
again after some seconds. So the ESP32 tries once and keeps no record of the
update, unlike on the other three.

That the controller answers again therefore proves nothing. The update counts
as confirmed only when the version in 91:5 is the one that was sent. If the
controller says `mcu_boot fail`, or runs another version, `boot` reports 5.
