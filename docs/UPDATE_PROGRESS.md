# Update steps on the MCU

While the ESP32 takes an update, and while a new image starts after one, the MCU is told how far
it is. The MCU firmware draws the step on its "Updating" screen, keeps the highest step it has
seen, and shows a step that goes down as a fault (red LED). This page is the contract between the
two firmwares: a number never changes its meaning, new ones are only added.

## Wire

Over MIIO only, as the stock module's own network state with an optional step:

```text
down MIIO_net_change updating        # an update, no step known
down MIIO_net_change updating 37     # an update at step 37 (an integer 0..100)
```

The step is not sent over Wi-Fi or the cloud. As for every network state, a value is sent when it changes, at the MCU's next
`get_down`; when several change between two polls, only the latest is sent. A step that goes
down is sent as it is: the ESP32 does not filter it.

The `net` query answers the token alone (`updating`).

## Steps

| Step | Meaning | Sent by |
|---:|---|---|
| 0..49 | share of the application's bytes **written** to the slot (not downloaded): `written × 49 / size` | the running image, during an update it writes |
| 50 | written, finalized, verified and selected: the restart follows | the running image |
| 51 | the new image runs and its UART to the MCU is up; first thing it sends | the new image |
| 52 | the base MAC in eFuse fails its CRC (`ESP_ERR_INVALID_CRC`, `0x109`); in an image that cannot use such a MAC nothing follows, in one that uses it (the release, below) the start goes on from 60 | the new image |
| 55 | the base MAC in eFuse was read and its CRC holds | the new image |
| 60 | the Matter stack is being started; Wi-Fi not yet | the new image |
| 65 | the Wi-Fi station started; its configuration is being restored | the new image |
| 70 | no network configured, and none is required for this start | the new image |
| 75 | joining the configured network | the new image |
| 80 | joined, with an IPv4 address | the new image |
| 90 | the start works: Matter, Wi-Fi started, the MCU answered a full readback | the new image |
| 93 | on the network; waiting for the holder of the LAN token to be heard | the new image |
| 97 | not confirmed and kept: the other slot holds nothing to go back to | the new image |
| 100 | confirmed by the checks this unit's configuration requires ([BOOT_HEALTH.md](BOOT_HEALTH.md)) | the new image |

After 100 or 97 has reached the MCU (at most 5 s), the network's own state is sent again and the
screen leaves "Updating". 52 stays shown when the image cannot use such a MAC: that start never reaches 100.

## A start after an update

The steps 51..100 are shown only while the image is **on trial** (not yet confirmed by boot
health, [BOOT_HEALTH.md](BOOT_HEALTH.md)): that is the indicator that this start follows an
update, kept in NVS and counted per start. A normal start of a confirmed image shows nothing but
the network state, which its first `get_down` gets whatever it is.

Every start of a trial image begins again at 51 and shows its steps from there: a restart in the
middle of a trial is a step down from wherever the previous start got to, and the MCU sees it.
The MCU reads only the step it finds at its next `get_down`, so a step that lasts less than a
poll can be passed over. 51 is not: the start waits for the MCU to read it, for at most 1 s, before
it goes on to the MAC check.
After three starts that did not confirm, the fourth gives the unit back before the UART exists,
and then the other image speaks.

The step of a start is a pure function of what the start has shown
(`main/update_progress.c`): the same start always shows the same steps, and it is recomputed once
a second. A step can go down within a start when what it shows does (a network that drops shows 75
again after 80, while the station joins again).

100 needs exactly what boot health needs to confirm the image, nothing more: on an update of this
firmware with no network configured, no address is asked for; with a network, the address and a
fabric or the LAN token's holder are.

### The MAC CRC error

Right after its first step the start checks the base MAC in eFuse block 0 against its CRC
itself (`base_mac_check()` in `main/app_main.c`): `esp_efuse_mac_get_default()` reports
`ESP_OK` for a wrong CRC once `CONFIG_ESP_MAC_IGNORE_MAC_CRC_ERROR` is set, and the start never
shows the CRC as holding when it does not. On a wrong CRC it shows 52 and waits for the MCU to
poll it, for at most 1.5 s. No eFuse is written.

- The release sets `CONFIG_ESP_MAC_IGNORE_MAC_CRC_ERROR=y` (owner's decision of 2026-12-09,
  `docs/DECISIONS.md`): the MAC is used as it is, as the stock firmware uses it. The start goes
  on: 52 stands where 55 would, then 60 onwards, and it can reach 100. 55 is never shown on such
  a unit.
- An image built without the option: the Wi-Fi start aborts on the error, and the steps of
  that start stay at 52, as before.

The Xiaomi identity is checked separately against its own record CRC over MAC, DID and key
(`main/xiaomi_identity.c`). A wrong MAC-only CRC does not make that record valid or invalid.

## An update this image writes

The LAN update and Matter OTA both take the maintenance lease first, which shows `updating`
without a step. Then:

- LAN: after every block written with `esp_ota_write()`, the step for the bytes written so far.
  After `esp_ota_end()` (the signature check) and the selection of the slot, 50, given
  2 s to reach the MCU, then the restart.
- Matter: once a second while the image processor writes, the step for its percentage complete,
  which counts the bytes it wrote to the slot. 50 at apply, after the identity check and before
  the processor selects the slot; the processor restarts 5 s later.

A failed or cancelled update releases the lease and the network's state is shown again. Neither
the selection of the slot nor the way back is changed by any of this.

## From the stock firmware to this one

The stock firmware's own update shows `updating` without a step, as it always did; this firmware
does not change the stock firmware and makes no steps up for it. The first number the MCU gets is
51, from this image once it runs and its UART is up. Limits on that path:

- What the stock firmware does between its download and the restart is its own: the MCU shows
  "Updating" without a step until the stock firmware restarts into the new image.
- Nothing is shown while the bootloader and this image's early start run (storage, boot health),
  before the UART exists.
