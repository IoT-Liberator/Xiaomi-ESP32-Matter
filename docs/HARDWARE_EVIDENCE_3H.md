# Hardware evidence — Xiaomi Air Purifier 3H mainboard (owner photos, 2026-10-27)

[C] denotes a confirmed observation. [V] marks an item to verify.

## Identity
- Mainboard **AC-M6-B01 REV 3-XR** [C]. Closes gaps-table row "Confirm board revision".
- Wi-Fi module **ESP-WROOM-32D** with a dual-core ESP32 and 4 MB flash [C].
  The single-core build is a firmware configuration choice.
- Main MCU **U6 = STM32F412RET6** (Cortex-M4, 512 KB, LQFP64) [C]. **J9** (6-pin, beside U6) = STM32 SWD —
  back silkscreen `3.3V GND SWDIO CLK SWO` (+1) [C]. Out of scope to program; documented for completeness.

## ESP32 programming
- **J5** (4-pin, beside the module) = ESP32 **UART0** header: **3V3 / GND / TX / RX** [C]
  (reference: jaromeyer/mipurifier-esphome photo of a REV3-BDR board, same header; back silkscreen reads
  `RX TX GND 3.3v` = the same header seen from behind). TX/RX are from the ESP's perspective → cross to the
  adapter (adapter RX ← board TX).
- **2-pin `1 2` header** directly under module pin 25: **pin 1 = GPIO0 (BOOT)**, pin 2 = GND [C].
  Short → download mode. **EN is not broken out** → enter the bootloader by powering up with the jumper on
  (or holding pin 1 to GND), remove jumper and power-cycle after flashing.
- GPIO2 = module pin 24 (strapping; must be low/floating at boot for download mode). The community bodged a
  wire there for a status LED; not needed for our firmware.

## ESP32 ↔ STM32 link (the MIoT ASCII UART, for the passive capture plan)
- **UART1 at module pins 27 = IO16 (ESP RX ← STM32 TX) and 28 = IO17 (ESP TX → STM32 RX)**, 115200 8N1 [C]
  (matches STOCK_UART_GAPS "UART1, 115200, TX17/RX16"; the community soldered directly on pins 27/28).
- Back-side **`RX` / `TX` pads at the module corner**: candidate test points for this link [V] — continuity
  vs pins 27/28 (vs 34/35 = UART0) decides. If they are the link, the stock sniff needs no soldering on the
  module: two RX inputs (logic analyzer or two adapters) on those pads + common GND.

## Back-side header map [C]
| Silkscreen | Function |
|---|---|
| `24v GND 5v PWM BRK FG` | fan motor (PWM, brake, FG tachometer) |
| `24v GND` | low-voltage power in |
| `SDA 3.3v STATE GND SCL` | I2C sensor (temp/humidity) with STATE |
| `RX TX SET GND 5V` | Plantower PMSx003-class PM2.5 laser sensor UART (5 V, SET) |
| `SCL GND LED_ON 3.3V SDA` | panel I2C + LED enable |
| 14-pin `GND 3.3V 5V SCL SDA INT RESET SDIN D/C S_SCL CS RED ORG GRN` | front panel = **J6** (I2C touch + SPI display + RGB) |
| `BOT_DOOR GND` | filter-door interlock switch |
| `3.3V GND SWDIO CLK SWO` (+1) | STM32 SWD = J9 |

## Power during programming — WARNING (dhewg/esphome-miot #104)
- **Never plug the mains cable while connected via UART.**
- The programmer must power the ESP32 **and** the rest of the 3V3 electronics on the board. Cheap adapters that
  rely on the USB-UART chip's weak internal 3.3 V regulator brown out → use an adapter with a dedicated
  regulator (e.g. AMS1117) or a DC bench supply on the low-voltage side.
- The documented Rev3-**XR** vs Rev3-**BDR** difference is this power-during-programming sensitivity, not the
  J5 pinout. jaromeyer #10 reports Rev3-XR working with the same procedure.

## Community flashing reports (HA thread "Link Xiaomi Air Purifier 3/3H with custom ESPHome firmware", #656741)
- Post #1 (Nerivec): AC-M6-B01 **REV3-BDR**, CH340E adapter + **external 3V3**; flashed with clips/duponts,
  no soldering; the screen can stay disconnected (device still works and flashes). The README's "double beep"
  on power-up for flashing is not reliable — just try whether the serial port opens. Newer ESPHome needed
  **`ignore_efuse_custom_mac: true`** (jaromeyer #21): the stock module carries a **custom MAC in eFuse BLOCK3**
  whose CRC newer IDF rejects → our firmware must tolerate it (see `main/xiaomi_identity.c`, read-only BLOCK3).
- Post #9 (Mahko_Mahko): flashed first try powering from the TTL adapter alone, dupont cables + pin headers only;
  **held GPIO2 low by hand while toggling power** (a dedicated "rig for pulling GPIOs"). Together with the
  jaromeyer photo's GPIO2 (pin 24) bodge this suggests GPIO2 may need to be pulled low on this board to enter
  download mode, in addition to GPIO0 — **try GPIO0 alone first; if esptool cannot connect, also pull GPIO2 low**.

## Reversibility (owner requirement: no irreversible change to the ESP32)
- Effective config: `SECURE_BOOT`, `FLASH_ENCRYPTION_ENABLED`/`SECURE_FLASH_ENC_ENABLED`,
  `BOOTLOADER_APP_ANTI_ROLLBACK`/`APP_ANTI_ROLLBACK` (eFuse counters) all **not set**. Signed updates use
  `SECURE_SIGNED_APPS_NO_SECURE_BOOT` + ECDSA = software check on OTA only; boot-time signature check off.
  A failed image is given up by the application through `otadata` in flash, not eFuse. Tooling performs no eFuse ops;
  firmware only **reads** eFuse (MAC, BLOCK3). ⇒ Every change lives in flash; a full 4 MB backup restores
  the stock state byte-for-byte. Never run `espefuse burn_*`; `espefuse summary` (read) is fine.

## Still open (needs the device)
- eFuse summary (flash encryption / secure boot / MAC) before any write.
- Full 4 MB flash backup (stock firmware + Xiaomi identity did/lan_token/mac) before any write.
- Bidirectional timestamped capture of the STOCK UART1 traffic per the 5-step plan in STOCK_UART_GAPS —
  the only way to close the timing/heartbeat/event rows with measurements; impossible after reflashing.
