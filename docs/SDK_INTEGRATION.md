# ESP32 Matter integration

The [six ESP32 profiles](PRODUCTS.md) use the same ESP-IDF and Matter
stack, application entry point, Wi-Fi broker and OTA transport. Each
application supplies its own endpoint registration, MCU protocol mapping
and boot checks. For user controls, see
[Matter capabilities](MATTER_FEATURES.md) and [MJSTG1 commands](../robot/docs/RVC_MAPPING.md).

## Pinned SDK pair

[The SDK lock](../sdk-versions.json) fixes the three source revisions.
Build them together using the [setup instructions](BUILDING.md#building-the-esp32-firmware).

| Source | Version | Commit |
| --- | --- | --- |
| ESP-IDF | `v6.0.3` | `76f5dedd9950a3012fee8fb7d5586df21fc67802` |
| ESP-Matter | `release/v1.6.1` | `ce699aebe332df35bda1c656aa9f8d3c65d940d8` |
| connectedhomeip | ESP-Matter submodule | `0998b87db7aeed765852b778e79cb7d2afb1f909` |

[Setup](../tools/setup-sdk.sh) uses the physical path of the SDK root so
Pigweed and GN see the same source labels even through a symlink.
The Python environment needs 3.11 or later for CHIP's bootstrap dependencies.
Set `IDF_TOOLS_PATH` before setup and activation to use a dedicated tools
directory. Export `ESP_MATTER_PATH` before sourcing its `export.sh`.

Managed components, including `espressif/cjson`, are pinned in
[dependencies.lock](../dependencies.lock). The device uses the ESP-IDF
PSA Crypto implementation for the [miIO codec](../main/miio_wire.c)
and [3H image verification](../main/stm32_update_store.c). Host tests
use OpenSSL.

### Local SDK changes

The [patch installer](../tools/apply-sdk-patches.py) compares file hashes
with [sdk-patches.json](../sdk-patches.json) before changing any checkout.
It accepts a fully patched checkout, applies patches to the original
pinned files and refuses mixed or unknown content. Setup and the purifier
build run the installer. Both product build helpers run
[check-sdk.py](../tools/check-sdk.py) to verify commits and patched files.

| Patch | Purpose |
| --- | --- |
| [Wi-Fi broker](../tools/sdk-patches/wifi-broker.patch) | Gives the broker station control during startup and coordinates network commits with fabric changes, fail-safe cleanup and factory reset. |
| [Cluster selection](../tools/sdk-patches/unused-clusters.patch) | Conditions the Level Control and Color Control code generation directories and the Level Control, Color Control and Scenes Management plugin macros on their SDK options. Purifier builds leave all three disabled. |
| [Start result](../tools/sdk-patches/start-result.patch) | Exposes `esp_matter::chip_init_result()` so the [Operating Profiles startup check](../main/matter_autocurve_check.cpp) can detect server or endpoint initialization failure even when `esp_matter::start()` returns `ESP_OK`. |

Both CMake projects compile a [corrected copy of NVS page recovery](../tools/nvs_page_fix.cmake)
in the build directory. Matching by namespace, type, key **and chunk index**
preserves the previous blob when power fails before the replacement index
is committed. The SDK checkout's `nvs_page.cpp` stays unchanged. The
[host check](../tools/nvs-host-check.sh) exercises the corrected source.
When upgrading ESP-IDF, check whether upstream already handles this case.

## Startup and station management

[app_main](../main/app_main.c) calls the product startup hooks, initializes
system NVS and networking, and starts the event loop and time service.
Each product initializes its MCU link and reads or creates the unit's
[commissioning record](FACTORY_DATA.md). The common factory provider supplies
the setup verifier and device information. Test attestation uses VID
`0xFFF2` and PID `0x8001`. The signed application descriptor distinguishes
firmware targets sharing that VID/PID.

The [broker adapter](../main/wifi_broker_platform.cpp) owns the ESP32
station. It applies the journaled configuration using RAM driver storage
and selects station mode at boot. This avoids starting in an inherited
Xiaomi hotspot mode and leaves the original driver settings available
for a return to the OEM application. MJSTG1 FULL starts its own
[setup hotspot](../robot/docs/SOFTAP.md) only on an eligible empty profile.

The journal keeps the requested policy. The adapter compares driver
readback with the request or the following ESP-IDF representations.

| Setting | Driver representation accepted by the broker |
| --- | --- |
| SAE password element method | Journal 0/1/2 maps to driver 1/2/3. An unspecified driver value maps to both methods. |
| RSSI minimum of zero or greater | −127 |
| Open minimum authentication with a password of at least eight bytes | WPA2-PSK |
| Mixed WPA/WPA2 or WPA2/WPA3 minimum | The stronger of the two |
| Listen interval zero | Driver default of 3 |

The [broker recovery guide](WIFI_BROKER.md) describes the durable
transaction. The release configurations allow eight fabrics and three
group keys per fabric. Changes to these values affect the
[Matter storage reserve](STORAGE_MAP.md).

## Endpoint model

| Endpoint | Purifiers | MJSTG1 FULL |
| --- | --- | --- |
| 0 | Root node, commissioning, access control, diagnostics, OTA Requestor, Time Synchronization with Time Zone, AC Power Source | Root node, commissioning, access control, diagnostics and OTA Requestor |
| 1 | Air Purifier with On/Off, Fan Control, Mode Select, HEPA, Operational State, Identify, Groups, Binding and [six measurement clients](BINDING_SOURCES.md#measurement-paths) | Robotic Vacuum Cleaner with Run Mode, Clean Mode, RVC Operational State, Identify and Power Source |
| 2 | Air Quality, PM2.5 in µg/m³, temperature in hundredths of °C and relative humidity in hundredths of a percent. PM1 and PM10 where supplied. | Absent |
| 3 | Electrical Sensor with estimated active power and cumulative energy for the current boot | Absent |

The purifier registers [Operating Profiles](OPERATING_PROFILES.md) as a CHIP server on EP1 outside safe mode. Its metadata requires View to read, Manage to invoke and permits no attribute writes.

Endpoint 1 also carries the manufacturer cluster `0xFFF2FC00`. Its
[LAN access command](MIIO_LAN_TOKEN_MATTER.md) is shared by the six
release profiles. The purifier adds [settings, diagnostics and lifecycle commands](MATTER_FEATURES.md).
The [robot registration](../robot/main/matter_rvc.cpp) adds the shared
command only. The isolated J1 build omits the broker and this extension.

## Concurrency and readback

The [purifier runtime](../main/matter_runtime.cpp) takes a snapshot of
the UART cache and overwrites a one-element queue. At most one CHIP work
item is pending. The CHIP task applies attribute changes. A reporting
guard prevents a state report from issuing a second write to the MCU.

The [poller](../main/miot_map_3h.c) advances after successfully queuing a
read, nominally every five seconds. The 3H cycle is core, core, extended.
The other four profiles add two core reads and a model-specific batch.
The model-specific batch polls filter life and used hours on all four,
plus filter days on 4 and 4 Pro. A missing tag can leave a value unavailable.
Purifier samples expire after 180 seconds. A sensor fault can invalidate
its readings sooner.

* **Power.** Toggle requires an idle transport and a matched power read
  following a power write. An acknowledgement alone cannot establish
  the resulting power state.
* **Speed.** Speed zero requests Off. For speed `s` above zero the
  [MCU adapter](../main/mcu_link_miio.c) requests power on, Favorite and
  level `s − 1` together. With `N` equal to the model's 12 or 15 levels,
  percent to speed rounds `percent × N / 100` up. The reverse rounds
  `speed × 100 / N` down. Current speed is [estimated from fresh RPM](MATTER_FEATURES.md).
* **Robot.** The [RVC planner](../robot/main/rvc_model.c) sequences the
  route write before Start. A successful command can mean that the action
  was queued. The subsequent MCU state determines operation, errors,
  battery and task completion. [RVC polling](../robot/docs/RVC_MAPPING.md#polling)
  adapts to robot activity.

## Commissioning

A commissioning window controls discovery. Reading a setup code is
independent of opening a window. On a boot with a saved network and a
fabric, the [BLE policy](SERVICE_LIFECYCLE.md#bluetooth-le-lifetime) can
release controller memory. An administrator can commission an additional
controller over IP. An armed fail-safe suspends LAN and Cloud while the
broker finishes the network transaction.

On removal of the final fabric the purifier requests a 300-second
DNS-SD-only window if no window is open. The robot's
[last-fabric policy](../robot/docs/SOFTAP.md#removing-the-last-matter-fabric)
can clear its station and restart when no independent access remains.
For initial pairing, see [commissioning](BUILDING.md#commissioning).

## Signed OTA and boot confirmation

The [requestor driver](../main/matter_ota.cpp) is registered before
`esp_matter::start()`. The pinned SDK binds the driver on DNS-SD
initialization, which can occur immediately on a provisioned device.
Matter OTA and the local miIO updater share an exclusive maintenance
lease and drain UART work before selecting a boot slot. Cancellation
clears pending timers. The robot waits for both BDX completion and
successful image verification before requesting apply.

**Matter OTA works without synchronized time.** The requestor uses relative
timers. The [clock service](TIME_SYNC.md) serves Cloud and schedule needs.
The [OTA guide](OTA.md) covers product and version checks, signatures and
the separate one-boot companion. Normal updates use ESP-IDF ECDSA
verification during installation. Hardware Secure Boot and flash encryption
are disabled. The original bootloader, partition table and eFuses stay
in place.

The [boot state machine](../main/boot_health_core.c) gives a trial up to
60 seconds for local health and up to 300 seconds from startup for network
reachability when configured. The purifier needs a synchronized link
and successful power and mode readback. The robot needs status, fault,
battery and charging data. A configured station needs an IPv4 address
and a viable access path through a fabric, an open commissioning window
or authenticated LAN. If LAN is the only access path on first install,
the unit must answer an authenticated request. An upgrade from a confirmed
image can pass with no saved network. See [boot health](BOOT_HEALTH.md) and
[robot recovery](../robot/docs/RVC_OTA.md#admission-and-recovery) for
fallback selection and cases with no usable rollback target.

See [validation](VALIDATION.md) for what the host checks, emulators and
physical trials cover.
