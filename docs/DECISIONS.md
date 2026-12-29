# Firmware design decisions

These decisions apply to the ESP32 applications in 0.9.2. The [feature guide](MATTER_FEATURES.md) lists implemented functions and missing Matter mappings. The [changelog](../CHANGELOG.md) records changes between releases.

For development builds, see the [shared purifier image](UNIFIED_IMAGE.md),
[Operating Profiles on EP1](OPERATING_PROFILES.md) and the [automatic MCU
update policy](MCU_UPDATE.md#by-itself). That policy can replace the original
controller application without a backup.

## Appliance boundaries

- **One application per model.** Five purifier builds and the MJSTG1 FULL build share a version, Wi-Fi broker, OTA support and Matter administration. Each has a distinct project identity, UART mapping and set of supported commands. The development VID/PID alone cannot select an image. See [product profiles](PRODUCTS.md).
- **The physical controller owns the appliance.** The ESP32 requests changes and reports readback. The MCU handles interlocks, fan control or robot motion. The original controller can stay in place. The ESP32 communicates with compatible purifier controllers over [MIIO and service 91](MIIO_EXTENSIONS.md). The robot uses its own [Amicro mapping](../robot/docs/MIOT_RPC.md).
- **Use standard Matter clusters where a mapping exists.** Purifiers expose Fan Control and Mode Select. The robot separates route, suction and operational state. Additional settings use a vendor cluster or miIO. Only the 3H exposes AutoCurve selectors. The regular 0.9.1 controller leaves continuous curve execution disabled. See [AutoCurve](AUTO_CURVE.md).

## Commissioning and local control

One [Wi-Fi broker](WIFI_BROKER.md) owns the station, credential journal and changes of network. Matter works without a Xiaomi account. Xiaomi integration can use an existing enrollment. Purifiers share BLE advertising between [Matter and Xiaomi setup](XIAOMI_BLE.md). MJSTG1 FULL uses a [SoftAP](../robot/docs/SOFTAP.md) for Xiaomi setup. The [Cloud client](XIAOMI_CLOUD.md) uses its own authenticated connection. The miIO UDP service is local.

The [primary device credential](MIIO_LAN_TOKEN_MATTER.md) is shared with Xiaomi integration when configured. A timed Matter administrator request reuses it and provisions it only if absent. This preserves current LAN clients. Granting administrator privileges on any fabric also grants access to the device's LAN control. The [security guide](SECURITY_NOTES.md) explains the consequences of shared test attestation and unencrypted flash.

The original 3H MCU sends the same reset request for both long gestures. The ESP32 honors it as a factory reset. A service 91 commissioning event can open a window without a reset. Check the [gesture table](LIFECYCLE_RECOVERY.md#before-pressing-both-3h-buttons) first.

## Updates and recovery

| Decision | Why it matters |
| --- | --- |
| Keep the [stock partition table](STORAGE_MAP.md), bootloader and two application slots. | Ordinary OTA replaces an application without changing the bootloader or programming eFuses. The [memory budget](SIZE_BUDGET.md) follows the signed slot size. |
| Verify OTA signatures in software. Hardware Secure Boot, flash encryption and eFuse anti-rollback stay off. | Stock devices keep their existing boot configuration. Version and identity checks happen in the running updater. |
| Admit normal [Matter and LAN updates](OTA.md) without a synchronized wall clock. | Signature, project and software version determine eligibility. [Schedules](MATTER_FEATURES.md#local-schedules) still require valid local time. |
| Check local startup and reachability in the application. | The ESP32 can return to a bootable previous slot when a trial fails. The [boot policy](BOOT_HEALTH.md) distinguishes first installation from updates, including devices with no saved network. |
| Reserve a separate maintenance operation for [one-boot XDUMPER](OTA.md#one-boot-matter-backup). | A matching same-version companion can run once. Its installation overwrites the inactive slot. A backup captures the resulting state. Normal OTA continues to require a newer version. |
| Store 3H MCU images in `mimcu` and verify project images independently with ECDSA P-256. | Controller updates are separate from ESP32 updates. Restoring the owner's original controller application leaves the external EEPROM alone. See [MCU updates](MCU_UPDATE.md). |

## Diagnostics and resource limits

The release configuration favors application space over verbose logs. The [diagnostic journal](DIAG_JOURNAL.md), [panel progress](UPDATE_PROGRESS.md) and [boot status](BOOT_HEALTH.md) provide information across restarts. On a base MAC CRC mismatch, the ESP32 reports the mismatch, keeps the programmed MAC and leaves eFuses unchanged. The Xiaomi identity record has a separate integrity check.

The [SDK integration notes](SDK_INTEGRATION.md) explain the pinned dependencies and patches. [Validation](VALIDATION.md) distinguishes host tests, emulated firmware and appliance observations.
