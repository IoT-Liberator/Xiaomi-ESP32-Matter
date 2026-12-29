# ESP32 storage map

The six release images use the manufacturer's **4 MiB, two-slot layout**.
Both purifiers and MJSTG1 FULL use [the same partition description](../partitions-stock.csv).
An [ESP32 application update](OTA.md) replaces the inactive application and
changes boot selection. It keeps the installed partition table and bootloader.
Startup and normal operation also write persistent settings.

**Keep a verified backup before replacing a slot.** An inactive slot may
still hold the original Xiaomi application. A [one-boot backup](OTA.md#one-boot-matter-backup)
captures flash after the maintenance operation has changed that slot.
An application image alone cannot recover the device's network settings,
Matter fabrics or factory data. Treat full-flash backups as private.

## What lives where

All offsets and lengths are hexadecimal bytes from the start of SPI flash.
Use the [storage map](../main/storage_map.c) and [layout verifier](../tools/storage_layout.py)
for the exact checks applied to this layout.

| Start | Length | Label | Use |
| --- | --- | --- | --- |
| `0x008000` | `0x001000` | Partition table | Describes the installed layout. |
| `0x009000` | `0x004000` | `nvs` | ESP-IDF system data and application namespaces. |
| `0x00D000` | `0x002000` | `otadata` | Boot selection for the two OTA slots. See [boot health](BOOT_HEALTH.md). |
| `0x00F000` | `0x001000` | `phy_init` | Reserved PHY data. |
| `0x010000` | `0x160000` | `miio_fw1` | Application slot `ota_0`. |
| `0x170000` | `0x160000` | `miio_fw2` | Application slot `ota_1`. |
| `0x2D0000` | `0x013000` | `test` | Unused by this firmware. |
| `0x2E3000` | `0x100000` | `mimcu` | [MCU image store](#mcu-image-store) for the separate STM32 updater. |
| `0x3E3000` | `0x010000` | `coredump` | Matter operational data. Flash crash dumps are disabled in these builds. |
| `0x3F3000` | `0x005000` | `devrec` | Device records. Registered at runtime in the gap between table entries. |
| `0x3F8000` | `0x004000` | `minvs` | Original Xiaomi settings. Read here. One write exists, see [below](#what-minvs-holds). |

The `test` entry uses the build description's app/test subtype.
A matching flash capacity alone cannot establish that an appliance has
these partitions. Check the [product profile](PRODUCTS.md) and layout
before choosing an image.

## Device records and Matter storage

The [storage roles](../main/storage_map.h) separate system settings, per-device
records and operational Matter credentials. The purifier and robot builds
route the SDK's NVS namespaces through their respective
[default settings](../sdkconfig.defaults) and [robot settings](../robot/sdkconfig.defaults).

| NVS area | Namespace | Contents |
| --- | --- | --- |
| `nvs` | `nvs.net80211`, `phy` | Wi-Fi library data and PHY calibration. The broker owns the saved station configuration. |
| `nvs` | `boot_health`, `ota_identity` and product-specific namespaces | Boot confirmation and update records. Purifiers also use `uart_guard`, `purifier` and, where enabled, `autocurve`. |
| `devrec` | `wifi_broker` | The [512-byte journal](WIFI_BROKER.md#journal-and-storage) stores previous and candidate network and enrollment snapshots with transaction state. |
| `devrec` | `chip-factory` | [Matter setup record](FACTORY_DATA.md), verifier and instance information. The shared development attestation chain is compiled into the image. |
| `devrec` | `xiaomi` | Device identity, primary miIO token and enrollment bootstrap data. |
| `coredump` | `chip-config`, `chip-counters` | Matter configuration, fail-safe data and counters. |
| `coredump` | `CHIP_KVS` | Fabrics, operational keys, access control, groups, bindings, sessions and persisted subscriptions. |
| `coredump` | `esp_matter_kvs`, `node` | Nonvolatile esp-matter attributes. |

### First use of the device-record range

The firmware checks the location and size of `coredump` and registers
`devrec` with `esp_partition_register_external()`. Registration checks for
overlap with installed partitions. A mismatched layout or failed registration
prevents initialization of Matter storage.

**First use can erase all 20 KiB of this gap.** The application reads each
page's state word. An active, full or freeing NVS page leaves recovery to
NVS. If no such page exists and the range contains non-erased data, the
firmware erases the range before initialization. An interrupted erase can
repeat on the next boot. The test uses page state, so it cannot identify
arbitrary data left by other firmware. In particular, do not store unrelated
data in this gap.

### What `minvs` holds

The [stock-record parser](../main/stock_records.c) reads compatible settings
from the manufacturer's storage during first migration. The [broker](../main/wifi_broker_platform.cpp)
checks the model, retains an existing enrollment and imports a network only
when it has no saved station configuration. A valid import can preserve the
Xiaomi account, primary LAN token, BLE registration, region and UTC offset.
The device uses its own factory identity. Cloud activation requires a valid
token, a supported region and an account.

A valid network can still be imported when enrollment cannot be persisted.
Once the journal exists it is authoritative. An unreadable or corrupt journal
does not trigger fresh import. A reset writes an empty network configuration
so the original network cannot silently return on reboot.

The Xiaomi account is the exception on purifiers. When the journal has none
and `minvs` has one, the next start takes it with its region and UTC offset.
The appliance keeps its own LAN token, which Matter can have given. This is
how an account bound under the original firmware arrives after a return from
it. An appliance that an older version reset is left alone until the original
firmware has run again, so a former owner's account does not come back.

Removing the account, in Xiaomi Home or by a factory reset, also deletes it
from `minvs`. The original firmware deletes a value by clearing the lowest bit
of the record's flag byte, `0xFF` to `0xFE`. This firmware does the same to
the live `ot_config.uid` record and writes nothing else there. A power cut
leaves the old state or the new one. The original token and network stay.

## What a Matter factory reset erases

[Local factory reset](LIFECYCLE_RECOVERY.md) removes ownership and network
state through the broker and Matter SDK. It preserves the setup record.
It operates on individual namespaces, with no whole-flash erase.

| State | After a completed local factory reset |
| --- | --- |
| Matter fabrics, keys, access control, groups, sessions, bindings, subscriptions and counters | Removed with `chip-config`, `chip-counters` and `CHIP_KVS`. |
| Saved Wi-Fi | Station settings return to defaults and the journal contains no network. |
| Xiaomi enrollment | Clears account ID, Cloud opt-in, BLE registration and UTC offset. Preserves region and radio country. |
| Primary miIO token | Replaces the existing token when present. A tokenless device stays tokenless at reset. |
| Matter onboarding payload, factory identity and eFuses | Preserved. |
| ESP32 application slots, PHY calibration, boot records and 3H MCU backups | Preserved. |
| `minvs` | On purifiers the Xiaomi account is deleted. The rest is preserved. |
| Purifier preferences | Reset clears schedules and air-quality policy. Calibration and the esp-matter attribute namespaces survive. |

Token renewal writes and checks the Xiaomi record before committing the
journal. If power fails between these steps, the existing journal still
selects the previous token and the reset is incomplete. The SDK's namespace
erases are separate operations. A power cut across the entire reset does
not have a single atomic outcome.

After commissioning, an authorized administrator on an existing fabric can
use the [0.9.2 Matter extension](MIIO_LAN_TOKEN_MATTER.md). The firmware
reuses the primary token from the committed journal or device record.
It provisions a token only when absent, persists it before returning it
and keeps the same credential across ordinary reads and restarts.

[Removing the Xiaomi account](XIAOMI_CLOUD.md#unbinding) preserves the
network, Matter fabrics and token. [Renewing a purifier's pairing code](FACTORY_DATA.md#replacing-the-record)
keeps the existing fabrics. Neither requires a factory reset.

### MJSTG1 LAN token after reset

MJSTG1 marks a locally generated token with `xiaomi/lan_private`
in `devrec` at factory reset and on first provisioning through Matter.
A stored token imported from Xiaomi keeps its existing treatment.
The marker applies only when the token in the device record
matches the committed journal. An unmarked existing token counts as
independent LAN access. Xiaomi enrollment or a reply to an authenticated
LAN request clears the marker. Discovery alone leaves it set.

When the [last committed Matter fabric is removed](../robot/docs/SOFTAP.md#removing-the-last-matter-fabric),
MJSTG1 checks for an account, Cloud opt-in, BLE registration or independent
LAN access. If none remains, the broker can clear the station in both journal
snapshots and restart for setup. It retains enrollment and the token.
Booting with zero fabrics alone does not trigger this operation.

## MCU image store

Every purifier profile links the [MCU updater](MCU_UPDATE.md).
The 0.9.2 ESP32 application and 0.9.1 controller image are installed
separately. Updating the ESP32 alone leaves controller firmware in place.

**The first store write erases all of `mimcu` if its label is missing or
unrecognized.** Startup alone does not initialize this store. The
[store implementation](../main/stm32_update_store.c) checks the partition
location and size before access. Each slot has a 4 KiB header sector.

| Relative offset | Allocated bytes | Purpose |
| --- | --- | --- |
| `0x00000` | `0x01000` | `MCUS` store label, format 1. |
| `0x01000` | `0x35000` | `app`, signed project controller image up to `0x34000` bytes. |
| `0x36000` | `0x35000` | `stock`, original controller application backup in slot format. |
| `0x6B000` | `0x03000` | `eeprom`, optional 8,192-byte EEPROM backup for storage only. |

These are the figures of the 3H. The files of the other models are larger:

| Model | `stock` | `eeprom` | Record of an update under way |
| --- | --- | --- | --- |
| 4 and 4 Pro | `0x3A000` | `0x73000` | `0x76000` |
| Smartmi | `0x3C000` | `0x77000` | `0x7A000` |
| Elite | `0x3C000` | `0x77000` | None |

A slot write invalidates the old header before writing content, verifies
the content and writes the commit marker last. The 52-byte `MCUI` header
records format, kind, length, SHA-256, CRC and commit marker. Incomplete
or invalid slots are treated as absent. The project image also requires
the trusted signature. Restoring stock uses its verified application
backup and leaves the EEPROM untouched. See [local MCU calls](MIIO_LAN.md#mcu-images).

## Sizing

The following numbers come from the [NVS sizing model](../tools/nvs_sizing.py)
for a purifier with MIoT extensions. Each 4 KiB page has 126 entries of
32 bytes. One page is kept free for collection. Capacities below count
usable entries before reserving room for replacement and fragmentation.

| Area | Pages | Usable entries | Modeled occupancy |
| --- | ---: | ---: | --- |
| `nvs` | 4 | 378 | 214 entries including an assumed Wi-Fi library footprint and two AutoCurve blobs. Older text profiles can occupy eight additional entries until erased. |
| `devrec` | 5 | 504 | 73 entries including temporary onboarding renewal data. The broker requires at least 146 available before writing the journal. |
| `coredump` | 16 | 1,890 | 766 entries for eight typical fabrics. Eight fabrics with every modeled table full would need 5,359 entries. |

The purifier retains the 9004 capacity of 13 dynamic endpoint slots.
ESP-Matter uses this setting to budget 48 groups per fabric. Only EP1
supports Groups. There are no scene servers in this build. The model
assumes new provisioning. Previously stored groups or scenes in NVS can
occupy additional space. No record cleanup accompanies the transition.

Both builds set **eight fabrics** as the upper limit. Actual capacity depends
on certificate sizes, groups, subscriptions, the controller's data
and the state of NVS. A device can run out of room for another fabric before
it reaches eight.

### Admission and recovery

The [storage rule](../main/matter_store_rule.c) budgets room for fragmentation,
replacement, internal records, follow-up writes, one fabric commit and
access-control growth. For 16 pages the floor is 227 entries. The normal
reserve is 326 entries plus 24 per fabric. Admission of a new fabric
requires the reserve for the resulting count, 73 entries for the addition
and 32 more per resulting fabric.

The [purifier build](../main/CMakeLists.txt) wraps NVS writes to Matter
storage and applies these rules when admitting fabric changes. A new
fabric can receive `TableFull` and an update can receive `ResourceExhausted`.
Ordinary writes that would consume the reserve return
`ESP_ERR_NVS_NOT_ENOUGH_SPACE`. Internal updates and writes that complete
an admitted operation have separate allowances. The [broker](WIFI_BROKER.md#joint-matter-and-wlan-decision)
also checks room for a fabric commit before its durable decision.

The purifier and MJSTG1 FULL both run the [startup check](../main/matter_storage_guard.c).
A store below reserve can still start. With fewer than 247 available entries
on this layout the startup check attempts to free persisted subscription
records. A controller may need to resubscribe. A failed list replacement
can leave a group key map, binding list or OTA provider list incomplete.
The controller may need to write the list again.

### A blob replacement and power loss

Both builds compile a [corrected copy of the pinned NVS page implementation](../tools/nvs_page_fix.cmake).
Recovery matches a chunk by number as well as key, namespace and type.
This keeps a partially written replacement from displacing the previous
chunk before its new index is committed. A single-record correction cannot
make writes across namespaces or partitions atomic.

## Returning to Xiaomi firmware

The original application can still use its own settings from `minvs`, without
the account when that was removed under this firmware.
It can also reinitialize system NVS if it encounters an incompatible
format. Its crash handler can write to `coredump`, overwriting Matter
data and reducing the capacity available on a subsequent installation.
Plan for recommissioning after a return to OEM firmware. Changing slots
cannot reconstruct overwritten contents or undo controller updates.

See [purifier recovery](BOOT_HEALTH.md) and [MJSTG1 restoration](../robot/docs/RVC_OTA.md#replacing-or-restoring-the-oem-application)
for the paths available on each product.

## Reproducing the checks

Run these commands at the repository root.

```sh
python3 tools/check-storage-access.py
python3 tools/nvs_sizing.py --ext
python3 tools/nvs_sizing.py --records device
python3 tools/nvs_sizing.py --ext --records typical
```

[Host tests](VALIDATION.md) exercise layout checks, journal recovery,
synthetic interrupted writes and MCU slot integrity. The model describes
the compiled storage policy and assumed workloads. It does not measure
an appliance's free entries, physical flash wear or power-loss behavior.
