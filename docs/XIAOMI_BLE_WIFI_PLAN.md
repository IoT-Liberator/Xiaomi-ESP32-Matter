# Setting up Matter and Xiaomi Home

The ESP32 stores one Wi-Fi network. Matter fabrics and the Xiaomi account are
independent. If either integration already has the appliance online, keep the
working network when adding the other service.

## First installation on a 3H

Keep the existing Xiaomi Wi-Fi network available for the first boot.
If the original slot is bootable, the firmware waits for the [trial
boot](BOOT_HEALTH.md) to finish before accepting new network settings.
A visible BLE advertisement alone does not mean provisioning is available.

If no network was imported, neither Matter commissioning nor Xiaomi BLE
can supply Wi-Fi during that trial. After three starts of 60 seconds each,
the 3H returns to the original application. The first boot saves a
[Wi-Fi journal](WIFI_BROKER.md#boot-migration-ota-and-reset) even if no
network was imported. If that journal survives the return to Xiaomi,
reinstalling Matter uses it again. Changing Wi-Fi in the Xiaomi application
alone cannot trigger a new import while the journal exists.

The unconfigured paths below apply after a confirmed installation, for
example after a factory reset, or when there is no bootable fallback
and the firmware admits commissioning immediately.

## Choose a setup path

| Starting state | Setup | Result |
| --- | --- | --- |
| Unconfigured appliance, Matter only | Use the [onboarding payload](FACTORY_DATA.md#the-onboarding-payload) with a Matter controller while commissioning is open. The controller supplies Wi-Fi if required. | Matter fabric and Wi-Fi. Xiaomi Cloud remains unconfigured. |
| Unconfigured purifier, Xiaomi Home first | Use [Xiaomi BLE provisioning](XIAOMI_BLE.md#wi-fi-provisioning) when FE95 is advertised. This requires a nonzero Xiaomi BLE product number. | The phone supplies Wi-Fi and Xiaomi enrollment details. The device joins Wi-Fi and can contact the regional Cloud service. |
| Unconfigured MJSTG1 FULL, Xiaomi Home first | Use the robot's [setup hotspot](../robot/docs/SOFTAP.md). | The same Wi-Fi broker receives the setup from the phone over the AP transport. |
| Xiaomi Home already online | Commission Matter on the existing network while the window is open. For an additional fabric, open a window from the current Matter administrator. | The appliance keeps the committed Xiaomi enrollment. |
| Matter already online, local miIO control wanted | Use a client supporting the [Matter administrator extension](MIIO_LAN_TOKEN_MATTER.md). | Access to local miIO without adding a fabric or enrolling in Xiaomi Cloud. |

**Smartmi (za1).** The current simulator supplies no Xiaomi BLE product
number and the release has no nonzero fallback. It advertises Matter during
commissioning. Xiaomi Home setup over FE95 depends on a compatible MCU
providing a product number and remains unverified on this model.

Xiaomi Home's initial Wi-Fi setup requires an unconfigured station. Obtaining
a LAN credential through Matter does not start that setup or bind an account.
See [features by interface](MIIO_COEXISTENCE.md) for what each app can control.

## What happens during setup

1. On first boot the [broker](WIFI_BROKER.md#boot-migration-ota-and-reset)
   looks for saved settings. When migration is applicable it imports compatible
   settings from the device's original storage. Later boots use the journal.
2. On purifiers, one [BLE coordinator](XIAOMI_BLE.md) schedules Matter
   commissioning and Xiaomi FE95 advertising. Connecting to one service
   does not authorize requests on the other. The robot's Xiaomi setup uses
   SoftAP independently of Matter commissioning.
3. The broker grants one setup operation at a time. It saves the previous
   network before trying a candidate. Association alone does not commit it.
   Xiaomi setup requires an IP address. Matter setup follows the commissioning
   transaction and its fail-safe.
4. An unsuccessful attempt rolls back to the saved state. A committed
   network survives reboot. WAN access, time synchronization and regional
   [Cloud login](XIAOMI_CLOUD.md) are separate from joining Wi-Fi.

## Interpreting setup progress

- **No setup advertisement** can be normal on a configured device. Check the
  [BLE lifetime](SERVICE_LIFECYCLE.md) and whether a Matter window is open.
- **Xiaomi BLE status 2** confirms that Wi-Fi has an address. **Status 3**
  indicates Cloud readiness. A delay between the two can reflect time
  synchronization or a Cloud connection attempt.
- **Matter works while Xiaomi Home is offline** when the local network is
  reachable but Cloud prerequisites are missing. Check enrollment, region
  and [time](TIME_SYNC.md) before changing network settings.

Keep setup payloads, account identifiers, credentials and diagnostic captures
private. Reset, account removal and changing Wi-Fi have different effects.
See [recovery and reset](LIFECYCLE_RECOVERY.md).
