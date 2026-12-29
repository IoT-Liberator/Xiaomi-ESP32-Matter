# Matter, miIO and Xiaomi Home on the same appliance

In 0.9.2 the [six ESP32 products](PRODUCTS.md) can join a Matter home without
a Xiaomi account. They can also keep an existing Xiaomi enrollment. Both
services use the same Wi-Fi station. Each has its own authorization rules.

## Which interface provides each feature?

| Task | Matter | Xiaomi or local interface |
| --- | --- | --- |
| Control a purifier | On/Off, Fan Control, Mode Select, filter status, air quality and other [purifier clusters](MATTER_FEATURES.md). Sensor availability depends on the MCU and sensor. | miIO and Xiaomi Cloud expose the product's [MIoT properties and actions](MIIO_LAN.md#properties). |
| Control MJSTG1 | RVC Run Mode, Clean Mode and Operational State, Identify and battery status. | [MIoT](../robot/docs/MIOT_RPC.md) also covers settings such as water level, volume and Do Not Disturb. See the [mapping by interface](../robot/docs/RVC_MAPPING.md). |
| Join Wi-Fi | Network Commissioning on endpoint 0 during setup. | [Xiaomi BLE setup](XIAOMI_BLE.md) requires a nonzero product number. The Smartmi simulator supplies none. MJSTG1 FULL uses a setup hotspot. |
| Add a Matter fabric | A Matter controller commissions the appliance. An existing administrator can open another commissioning window. | A local client can obtain the [Matter onboarding payload](FACTORY_DATA.md#the-onboarding-payload). Adding a Xiaomi account alone creates no fabric. |
| Authorize a miIO client | The **project-specific** endpoint 1 command is available to an existing Matter administrator. | miIO authenticates local calls with the device's primary token. Xiaomi Cloud enrollment is optional. |
| Update ESP32 firmware | The OTA Requestor accepts a compatible signed upgrade from a Matter Provider. | [Local OTA](MIIO_LAN.md#authenticated-local-ota) accepts signed project updates. Installation from Xiaomi firmware uses a separate [Xiaomi OTA package](OTA.md). |
| Back up the device or restore OEM | Neither operation is a standard Matter control or a normal Matter upgrade. | [Authenticated LAN maintenance](MIIO_LAN.md#one-boot-application-backup) starts XDUMPER for one boot. Backup transfer uses BLE. MJSTG1 supports a separate [persistent OEM restore](../robot/docs/RVC_OTA.md#replacing-or-restoring-the-oem-application) of the exact 2.0.8 application with a signature trusted by the installed build. A local backup alone is insufficient. |
| Update the appliance controller | Matter OTA updates the ESP32 only. | The 0.9.2 release offered a separate local MCU installer on 3H. The [current development build](MCU_UPDATE.md#by-itself) can update all five purifier controllers automatically without a backup. MJSTG1 keeps its original controller. |

A controller may hide some standard clusters and most manufacturer extensions.
Use the linked product tables to distinguish what firmware exposes from what a
particular app displays.

## Credentials and service lifetime

- **Matter** uses a fabric and its access control list. The [LAN token
  extension](MIIO_LAN_TOKEN_MATTER.md) uses the current administrator session.
  It returns the existing device token, creating and saving one only if absent.
  It leaves Wi-Fi, Xiaomi enrollment and fabric membership unchanged.
- **miIO LAN** uses that single device credential. It remains usable without
  Internet service. A Matter administrator who obtains it can use authenticated
  LAN functions, including maintenance. Treat it as sensitive.
- **Xiaomi Cloud** uses device identity and account enrollment. The device token
  is also used by the Xiaomi integration when configured. The Matter command
  neither authenticates the Xiaomi account owner nor returns an account
  password or OAuth credentials.
- **Xiaomi BLE** registration has separate state. The setup service and Matter
  share radio time on purifiers. Setup availability depends on network state
  and commissioning windows.

See [setup and migration](XIAOMI_BLE_WIFI_PLAN.md), [Wi-Fi persistence](WIFI_BROKER.md),
[Cloud behavior](XIAOMI_CLOUD.md) and [service startup](SERVICE_LIFECYCLE.md).
