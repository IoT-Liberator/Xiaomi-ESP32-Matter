# Xiaomi ESP32 Matter documentation

**[What works over Matter?](MATTER_FEATURES.md)** Check the controls and readings for your model, the functions that need a compatible controller, and the features that have no Matter mapping. The [product list](PRODUCTS.md) matches each appliance to its firmware.

## Install, commission or update

| Goal | Guide |
| --- | --- |
| Choose an image for a purifier or robot | [Downloads by model and installed firmware](OTA.md) |
| Save a local ESP32 backup | [One-boot backup](OTA.md#one-boot-matter-backup) and [Bluetooth LE client](https://github.com/IoT-Liberator/Xiaomi-ESP32-XDUMPER/blob/main/docs/BACKUP.md) |
| Set up a purifier | [Build and commission](BUILDING.md) · [3H board and backup scope](HARDWARE_EVIDENCE_3H.md) |
| Set up the Mi Robot Vacuum-Mop Essential | [MJSTG1 guide](../robot/README.md) · [Robot updates](../robot/docs/RVC_OTA.md) |
| Understand access and recovery | [Commissioning data](FACTORY_DATA.md) · [Security and OTA signatures](SECURITY_NOTES.md) · [Reset and recovery](LIFECYCLE_RECOVERY.md) |
| Diagnose an update | [Panel progress](UPDATE_PROGRESS.md) · [Boot confirmation](BOOT_HEALTH.md) · [Diagnostic journal](DIAG_JOURNAL.md) |

## Use the appliance

- [Operating Profiles](OPERATING_PROFILES.md) defines the setup interface, typed data, access privileges and appliance mappings.
- [Purifier endpoint contract](MATTER_ENDPOINTS.md) lists current roles and paths to review when upgrading from 9003 or the experimental 9004 selector layout.
- [Cooperative Auto](COOPERATIVE_AUTO.md) covers the UART contract, opt-in and OLED commands. [Binding external sensors](BINDING_SOURCES.md) describes the six clients and fabric-scoped subscriptions.
- [Matter capabilities](MATTER_FEATURES.md) covers standard clusters, vendor controls, model differences and implementation limits.
- [AutoCurve](AUTO_CURVE.md) covers ESP32 profile selection with a controller that runs the curve. The [robot mapping](../robot/docs/RVC_MAPPING.md) explains cleaning, suction, battery and docking.
- [Local and cloud interfaces](MIIO_COEXISTENCE.md) compares Matter, [miIO LAN](MIIO_LAN.md), [Xiaomi Cloud](XIAOMI_CLOUD.md) and [Xiaomi BLE](XIAOMI_BLE.md). See [Matter administration of LAN access](MIIO_LAN_TOKEN_MATTER.md) for the shared device credential.
- [Network setup](XIAOMI_BLE_WIFI_PLAN.md), [Wi-Fi broker](WIFI_BROKER.md), [service lifecycle](SERVICE_LIFECYCLE.md) and [time synchronization](TIME_SYNC.md) explain how the services share one network.

## Develop and test the ESP32 firmware

- [Developer guide](DEVELOPER_GUIDE.md) · [SDK integration](SDK_INTEGRATION.md) · [Project decisions](DECISIONS.md)
- [Flash layout](STORAGE_MAP.md) · [Memory budget](SIZE_BUDGET.md) · [BLE footprint](BLE_SIZE_STUDY.md)
- [Test coverage](VALIDATION.md) · [Hardware testing](HIL_TESTING.md) · [3H simulation](../sim/cortexsim/README.md) · [Additional purifiers](../sim/purifiers/README.md) · [Robot simulation](../sim/rvc/README.md)

## Where the two processors meet

The ESP32 handles Wi-Fi, Matter and OTA. The separate controller operates the appliance. The [UART protocol](MIOT_PROTOCOL.md), [transport modules](TRANSPORT_IMPLEMENTATION.md) and [service 91 extensions](MIIO_EXTENSIONS.md) describe their interface. See the [stock UART contract](STOCK_UART_CONTRACT.md), [compatibility limits](STOCK_UART_GAPS.md) and [external references](EXTERNAL_UART_RESEARCH.md) for the original 3H controller.

[One image for five purifiers](UNIFIED_IMAGE.md) explains the build that finds its model at the start.

The [controller update guide](MCU_UPDATE.md) covers all five purifiers, including [automatic installation without a backup](MCU_UPDATE.md#by-itself). For controller firmware, drivers, board layouts and the simulator scenarios, use the [Xiaomi STM32 Embassy documentation](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/README.md).
