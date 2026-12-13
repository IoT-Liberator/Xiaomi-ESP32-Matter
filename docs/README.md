# Xiaomi ESP32 Matter documentation

Start with the [product profiles](PRODUCTS.md) and choose [Mi Air Purifier 3H](BUILDING.md) or [Mi Robot Vacuum-Mop Essential](../robot/README.md). The [STM32 controller documentation](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/tree/main/docs/rust-rewrite) lives with its Rust sources.

## Mi Air Purifier 3H

The ASCII UART transport is integrated with real ESP-Matter 1.6.1 endpoints, per-device BLE/Wi-Fi commissioning and a signed Matter OTA Requestor on ESP-IDF 6.0.3.

Read [SDK integration](SDK_INTEGRATION.md) for the actual endpoint model and remaining limitations, [OTA](OTA.md) for the provider test procedure, and [HIL testing](HIL_TESTING.md) for outstanding device validation.

[Transport implementation](TRANSPORT_IMPLEMENTATION.md) records the earlier standalone IDF5.4.1 milestone. It is historical evidence, not the current build configuration. Protocol discoveries and unresolved hardware semantics remain in [stock UART gaps](STOCK_UART_GAPS.md).

On 2026-12-11 the image ran on two real 3H units: Matter commissioning with Apple Home, the Xiaomi cloud and MIIO LAN worked, and ESP32 updates over the LAN and from the stock firmware installed it ([HIL testing](HIL_TESTING.md)). Regional AQI/HomeLocation, measured RPM-to-step calibration and additional reset/button lifecycle behavior remain open.

- [Building, commissioning and updating](BUILDING.md)
- [Developer guide](DEVELOPER_GUIDE.md)
- [Matter features, binding, schedules and provisional calibration](MATTER_FEATURES.md)
- [Auto and Sleep curve profiles: the ESP32 side](AUTO_CURVE.md)

- [Lifecycle, recovery and release policy](LIFECYCLE_RECOVERY.md)
- [Service lifecycle](SERVICE_LIFECYCLE.md) — which services the ESP32 starts, and when.
- [Time synchronization (SNTP)](TIME_SYNC.md)
- [Diagnostic journal](DIAG_JOURNAL.md) — what a unit without a UART records across a restart.
- [MIIO LAN/Cloud and BLE coexistence assessment](MIIO_COEXISTENCE.md)

- [MIIO LAN foundation and local OTA](MIIO_LAN.md) — 0.5.0 implemented scope and remaining Cloud/BLE work.

- [Experimental Xiaomi Cloud OTS](XIAOMI_CLOUD.md) — 0.6.0 login, shared control, property reports and explicit remaining BLE work.

- [Xiaomi BLE and shared Wi-Fi implementation prerequisites](XIAOMI_BLE_WIFI_PLAN.md) — recovered status/reset semantics, journal model and exact SDK integration gaps.

- [Storage map](STORAGE_MAP.md) — the one partition layout (the manufacturer's, never rewritten), what lives in which partition, what a factory reset erases, the NVS sizing for eight fabrics with its evidence, and the gate and reserve that keep Matter's storage from running out of space.

- [MCU images](MCU_UPDATE.md) — the store in `mimcu`, delivery over the authenticated LAN, the sender for the stock bootloader's update window, what of that handshake is specified and what is not, and the way back to the stock MCU firmware.

- [Matter factory data](FACTORY_DATA.md) — the record a unit draws itself, the common test attestation chain in the image and the onboarding payload over MIIO LAN.

- [Security notes](SECURITY_NOTES.md) — what the test attestation and the common key mean, who can read a unit's onboarding payload, and the random numbers before the radio is up.

- [MCU link: MIIO and its extensions](MIOT_PROTOCOL.md) — the implemented MIoT ASCII transport;
  [MIIO extensions](MIIO_EXTENSIONS.md) — the service-91 contract with this project's STM32
  firmware.
- [Stock ESP32–STM32 UART contract](STOCK_UART_CONTRACT.md) (historical reconstruction),
  [external UART research](EXTERNAL_UART_RESEARCH.md) and
  [hardware evidence of the 3H mainboard](HARDWARE_EVIDENCE_3H.md).

- [Boot health check](BOOT_HEALTH.md) — how the application confirms a new image or gives it up, where that state lives, and what an application cannot cover.
- [Update steps on the MCU](UPDATE_PROGRESS.md) — the 0..100 steps an update and the start after it send to the MCU over MIIO.

- [Decision journal](DECISIONS.md) — the owner's decisions, what each gave up and what stands in its place.

- [Size and memory budget](SIZE_BUDGET.md) — the stock-slot limit, every size lever with its measured effect, and the diagnostics that remain.

- [The vendor's Bluetooth LE side beside Matter's](XIAOMI_BLE.md) — one owner of advertising and of the NimBLE host behind `CONFIG_XIAOMI_BLE` (on in the 3H image since 2026-12-11): the arbitration rule and its numbers, the FE95 advertisement and service, routing, and what is a refusing stub.
- [Size study: the vendor's Bluetooth LE side](BLE_SIZE_STUDY.md) — whether the Bluetooth LE work of issues #14 to #17 fits, measured with a probe, and which levers could pay for it.

- [Active shared Wi-Fi broker](WIFI_BROKER.md) — 0.7.0 endpoint-0 driver, joint fabric recovery, OTA migration and LAN/Cloud enrollment.

- [Validation](VALIDATION.md) — a dated record of verification runs.

## Rust STM32 firmware

- [Progress](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/PROGRESS.md) and the
  [site plan](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/SITE_PLAN.md) — target architecture, Renode CI and work packages (plan only).
- ESP32 side of the MCU: [ESP32 build targets](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/BUILD_TARGETS.md),
  [MCU link service](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/LINK_SERVICE.md),
  [MIIO parity with the stock v17 MCU](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/MIIO_PARITY.md).
- Start and update: [stock bootloader](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/STOCK_BOOTLOADER.md),
  [startup after the stock bootloader](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/HANDOFF.md),
  [boot-attempt stage](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/BOOT_ATTEMPT.md),
  [stock update entry](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/UPDATE_ENTRY.md),
  [stock-compatible slot images](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/IMAGE_FORMAT.md).
- Control and safety: [motor safety supervisor](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/SUPERVISOR.md),
  [supervisor deadline](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/SUPERVISOR_DEADLINE.md),
  [fault stop](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/FAULT_STOP.md),
  [Auto and Sleep as continuous curves](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/AUTO_CURVE.md),
  [filter life](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/FILTER_LIFE.md).
- Panel: [front-panel input](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/PANEL_INPUT.md), [OLED UI](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/UI_OLED.md).
- Hardware: [pin map](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/PINMAP_AC-M6-B01.md),
  [EEPROM layout of stock v17](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/EEPROM_LAYOUT.md),
  [PM2008M UART protocol](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/PM2008M_UART.md),
  [PMS5003 UART protocol](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/PMS5003_UART.md).
- Drivers: [button](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/DRIVER_BUTTON.md), [buzzer](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/DRIVER_BUZZER.md),
  [door and fan](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/DRIVERS_DOOR_FAN.md), [settings EEPROM](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/DRIVER_EEPROM.md),
  [OLED panel](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/DRIVER_OLED.md), [particulate sensor](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/DRIVER_PMS.md),
  [filter RFID](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/DRIVER_RFID.md), [temperature and humidity](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/DRIVER_TH.md).
- Simulation and CI: [simulation decisions](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/SIMULATION.md),
  [simulating the installation and the way back](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/END_TO_END_SIMULATION.md),
  [Rust MCU CI](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/CI.md), [Rust dependencies](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/DEPENDENCIES.md).
