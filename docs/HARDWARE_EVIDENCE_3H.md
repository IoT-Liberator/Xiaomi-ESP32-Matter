# Mi Air Purifier 3H hardware and recovery

This guide covers the **AC-M6-B01 REV 3-XR** mainboard. The ESP-WROOM-32D module contains a dual-core ESP32 and 4 MiB of SPI flash. The project uses a single-core ESP32 build. U6 is the separate STM32F412RET6 controller that handles the fan, sensors, interlocks and panel. The [controller project](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/README.md) maintains the MCU pin maps and driver documentation.

## What the backup covers

Both tested 3H units have full 4 MiB ESP32 flash backups and eFuse summaries. In the authenticated Matter backup trials, each unit returned 124 bytes of software-readable eFuse data across blocks 0–3. The flash SHA-256 matched the appliance's digest, the eFuse file matched the client report, and both units returned to Matter. These trials used earlier 0.9.1 builds.

[XDUMPER](https://github.com/IoT-Liberator/Xiaomi-ESP32-XDUMPER/blob/main/docs/BACKUP.md) installs into the inactive application slot. It copies the previously running application back into that slot before taking the snapshot. **A complete snapshot describes the flash at that point.** It cannot recover an older image that the installation overwrote. Keep any earlier factory backup separately. The STM32 application and the external settings EEPROM have separate storage.

The eFuse file is a readback for reference. It is separate from the flash image. A flash restore cannot change the chip's eFuses. Keep the files, identifiers and credentials private.

## Firmware and boot policy

| Mechanism | Project configuration |
| --- | --- |
| ESP32 hardware Secure Boot | Disabled by design. The original bootloader stays on the appliance. |
| Signed application updates | The running firmware checks the ECDSA signature before selecting an update. |
| Flash encryption and eFuse anti-rollback counters | Disabled. The firmware does not program eFuses. |
| Failed update recovery | The application checks startup health and can select a viable previous slot through OTA metadata in flash. |

The build option `CONFIG_SECURE_BOOT_BUILD_SIGNED_BINARIES` generates signed applications. Hardware Secure Boot is controlled separately by `CONFIG_SECURE_BOOT`, which is off. The release configuration enables `CONFIG_SECURE_SIGNED_ON_UPDATE_NO_SECURE_BOOT` and leaves boot-time signature checking off. See [security notes](SECURITY_NOTES.md), [boot health](BOOT_HEALTH.md) and the [flash layout](STORAGE_MAP.md).

The firmware reads the factory identity and tolerates the base MAC CRC mismatch observed on a 3H. It leaves the stored MAC and CRC intact. The [startup display](UPDATE_PROGRESS.md) distinguishes this case from a failed start.

## ESP32 connectors

**Disconnect mains power before connecting a serial adapter.** Use a suitable low-voltage supply for the whole 3.3 V rail. An undersized adapter regulator can cause brownouts.

| Connection | Function |
| --- | --- |
| J5 beside the module | UART0 programming header. The rear labels are `RX TX GND 3.3V`. Board TX goes to adapter RX and board RX to adapter TX. |
| Two-pin header beneath module pin 25 | Pin 1 is GPIO0 and pin 2 is ground. GPIO0 low at power-up selects download mode. Remove the jumper before normal startup. EN has no separate header. |
| Module pin 24 | GPIO2 must be low or floating at reset for download mode. |
| Module pins 27 and 28 | UART1 connects the processors at 115200 baud, 8N1. GPIO16 receives from the STM32 and GPIO17 transmits to it. |

The module pin numbers identify the [MIIO UART link](MIOT_PROTOCOL.md). The rear corner pads marked RX and TX alone do not identify which UART they carry.

## Mainboard connectors

| Silkscreen | Function |
| --- | --- |
| `24v GND 5v PWM BRK FG` | Fan power, PWM, brake and tachometer |
| `24v GND` | Low-voltage input |
| `SDA 3.3v STATE GND SCL` | Temperature and humidity sensor |
| `RX TX SET GND 5V` | Particle sensor UART and supply |
| `SCL GND LED_ON 3.3V SDA` | Panel I²C and LED enable |
| J6, 14 pins | Front panel touch, SPI display and RGB |
| J9 beside U6, `3.3V GND SWDIO CLK SWO` and one extra pin | STM32 SWD |
| `BOT_DOOR GND` | Filter door interlock |
