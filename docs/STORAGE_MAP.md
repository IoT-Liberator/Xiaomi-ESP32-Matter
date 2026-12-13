# Storage map

Where the firmware keeps persistent data, what a Matter factory reset erases, and how much room
the data need. Nothing here has run on a device: the image is built and checked by CI, the map
and the sizing model are tested on the host. "Unverified" below always means "until hardware".

## One layout: the stock layout

The firmware is built for one partition table, the manufacturer's: **the stock layout**. The
table that is on a unit stays there. `partitions-stock.csv` describes it, for building and
verifying; nothing in this repository writes a partition table, a bootloader or `otadata` to a
unit, with the one exception of the boot health check, which rewrites one sector of `otadata`
([BOOT_HEALTH.md](BOOT_HEALTH.md)). Why there is no other layout is in
[DECISIONS.md](DECISIONS.md).

| | |
|---|---|
| Partition table | `partitions-stock.csv`, named by `sdkconfig.defaults` |
| Build | `./tools/build-firmware.sh` |
| Storage map | `main/storage_map.c` |
| Application slot | 0x160000 |
| Verify | `tools/verify-firmware.py` |

`main/storage_map.h` is the only interface through which application code learns where data
live, and `main/storage_map.c` the only source that names a partition.

### What lives where

| Data | Reached through | Where |
|---|---|---|
| ESP-IDF system storage: Wi-Fi library (`nvs.net80211`), PHY calibration (`phy`) | ESP-IDF default NVS partition, fixed by ESP-IDF to the label `nvs`; role `STORAGE_SYSTEM` | `nvs` (0x9000, 16 KiB) |
| Application namespaces `ota_identity`, `uart_guard`, `purifier` | `nvs_open()`, the same default partition | `nvs` |
| Boot health record (`boot_health`/`state`, 28 bytes; [BOOT_HEALTH.md](BOOT_HEALTH.md)) | `nvs_open()`, the same default partition | `nvs` |
| Wi-Fi broker journal (`wifi_broker`/`state`, 512 bytes) | `STORAGE_WIFI_JOURNAL` | `devrec`: the registered range 0x3F3000 + 0x5000 (below) |
| Per-device Matter factory record (`chip-factory`) | `STORAGE_FACTORY` and `CONFIG_CHIP_FACTORY_NAMESPACE_PARTITION_LABEL` | `devrec`: drawn by the unit at its first start, without attestation material, which is part of the image ([FACTORY_DATA.md](FACTORY_DATA.md)) |
| Xiaomi enrollment record (`xiaomi`: device id, MAC, LAN token, account) | `STORAGE_XIAOMI` | `devrec` |
| connectedhomeip configuration (`chip-config`) | `STORAGE_MATTER_CONFIG`, `CONFIG_CHIP_CONFIG_NAMESPACE_PARTITION_LABEL` | `coredump` |
| connectedhomeip counters (`chip-counters`) | `STORAGE_MATTER_COUNTERS`, `CONFIG_CHIP_COUNTERS_NAMESPACE_PARTITION_LABEL` | `coredump` |
| connectedhomeip key-value store (`CHIP_KVS`: fabrics, keys, access control, groups, sessions, subscriptions) | `STORAGE_MATTER_KVS`, `CONFIG_CHIP_KVS_NAMESPACE_PARTITION_LABEL` | `coredump` |
| esp-matter non-volatile attributes (`esp_matter_kvs`, `node`) | `STORAGE_MATTER_ATTRIBUTES`, `CONFIG_ESP_MATTER_NVS_PART_NAME` | `coredump` |
| MCU images: the image to offer to the STM32, the backup of its stock image and of its EEPROM ("MCU image store" below; only in the image for an MCU that runs this project's firmware) | `STORAGE_MCU_IMAGES`, raw partition, through `storage_map_mcu_images_read/write/erase()` | `mimcu` (0x2E3000, 1 MiB) |
| Manufacturer's records | `STORAGE_STOCK_RECORDS`, read-only | `minvs` (0x3F8000, 16 KiB): never written; read once, by the migration of the stock settings (`storage_map_stock_records_read()`) |
| Core dump | not written by this firmware | none: the partition is Matter storage. `sdkconfig.defaults` sets `CONFIG_ESP_COREDUMP_ENABLE_TO_NONE`; the verifier requires it and rejects a core dump to flash |

The stock table, from a flash dump and a boot log of a stock unit: `nvs` data/nvs 0x9000 +
0x4000; `otadata` data/ota 0xD000 + 0x2000; `phy_init` data/phy 0xF000 + 0x1000; `miio_fw1`
app/ota_0 0x10000 + 0x160000; `miio_fw2` app/ota_1 0x170000 + 0x160000; `test` 0x2D0000 +
0x13000; `mimcu` data/0xFD 0x2E3000 + 0x100000; `coredump` data/coredump 0x3E3000 + 0x10000;
`minvs` data/0xFE 0x3F8000 + 0x4000. The type and subtype of `test` are not recorded in the
project's notes: the file describes it as app/test, and that field is an assumption. Whether any
stock entry carries a flag (encrypted, read-only) is not recorded either; the file sets none.
`test` and `phy_init` are not used. The 0x5000 bytes between `coredump` and `minvs`, which the
table leaves unallocated, hold the device records (next section).

### A development board flashed by cable

A bare ESP32 board has no table of its own to keep, so it gets the same one. After a build, one
command writes the bootloader, the table, the initial `otadata` and the application that the
build produced for exactly this layout:

```sh
(cd build-matter && esptool.py --chip esp32 --port "$PORT" write_flash --flash_size 4MB \
  0x1000 bootloader/bootloader.bin 0x8000 partition_table/partition-table.bin \
  0xd000 ota_data_initial.bin 0x10000 airpurifier_3h_matter.bin)
```

The offsets are the stock table's. **Never on a purifier**: its bootloader, table and `otadata`
are the manufacturer's and stay, and a unit receives this firmware as an application image only.
The board then behaves like a unit at its first start: the device record range is erased flash,
and the image draws its factory record. Nothing in the repository runs this command, and it has
not been run.

A board has no Xiaomi enrollment record either, and nothing on it writes one. For tests of the
MIIO LAN service a developer builds one from values of their own:

```sh
tools/dev-enrollment.py --identity private.json --out devrec.bin
```

`private.json` holds `device_mac` (the board's own Wi-Fi station address), `did` and `lan_token`,
and `account_uid` with `--enable-cloud`; `cloud_region` is optional and names one of the regions
the image serves ([XIAOMI_CLOUD.md](XIAOMI_CLOUD.md), "Regions"). The tool builds the device record range as an NVS image,
0x5000 bytes, with the namespace `xiaomi` in it, and prints the one command that writes it:
`esptool.py --chip esp32 --port "$PORT" write_flash 0x3f3000 devrec.bin`. Offset and size are
the gap `tools/storage_layout.py` computes from the table, the tool has no option for either,
and a table or layout in which that gap is not the range below `minvs` gets no image
(`tests/dev_enrollment_test.py`). CI also opens the image with the NVS library of the pinned
ESP-IDF (`tools/nvs-host-check.sh`). **A test board only**: the image replaces the whole range,
so the board loses its Wi-Fi journal and draws a new factory record at its next start, and on a
purifier it would replace records the unit cannot get back. The device key is not in this
record; the firmware reads it from the eFuse block the manufacturer wrote, so such a board
answers on the LAN and cannot log in to the Cloud. The tool reads no device and flashes nothing.

### The device records: a range registered outside the table (owner decision, 2026-11-28)

The stock `nvs` partition has four NVS pages. They cannot hold ESP-IDF system storage together
with the Wi-Fi broker journal and the factory record (about 250 entries against the journal's
write floor of 232). The owner decided: the journal, the per-device factory record and the Xiaomi
enrollment record live in the unallocated flash after `coredump`, **0x3F3000 to 0x3F7FFF, 20 KiB,
five NVS pages**, and `nvs` keeps ESP-IDF system storage and the application's small namespaces
alone. The partition table on the unit is not touched and `partitions-stock.csv` has no entry for
the range.

How it is done, with what was read in the pinned ESP-IDF (`sdk-versions.json`):

- `storage_map_init_matter()` (`main/storage_map.c`) calls
  `esp_partition_register_external(NULL, 0x3F3000, 0x5000, "devrec", data, nvs, &partition)`.
  With a NULL chip the function uses the internal flash (`esp_flash_default_chip`), checks that
  the range ends inside the chip (`ESP_ERR_INVALID_SIZE` otherwise), loads the partition table,
  and refuses with `ESP_ERR_INVALID_ARG` a range that overlaps any partition already known on
  that chip, table entry or registered, by the half-open interval test of
  `bootloader_util_regions_overlap()`. The entry is allocated on the heap (one list item), is
  marked user-registered, and lives until it is deregistered; nothing in the firmware deregisters
  it, so the pointer is valid until restart. It is not encrypted (flash encryption is off, and a
  data/nvs partition would not be encrypted with it on either). Nothing is written to flash by
  the registration: it exists in RAM, and has to be repeated at every start.
- NVS is then initialised on it with `nvs_flash_init_partition_ptr()`. From then on the label
  resolves like any other: `NVSPartitionManager::init_partition("devrec")`, which connectedhomeip
  calls for the factory namespace, returns `ESP_OK` as soon as `lookup_storage_from_name()` finds
  the storage, and `nvs_open_from_partition()` and `nvs_get_stats()` resolve the label the same
  way. Because the entry is registered with type data and subtype nvs,
  `esp_partition_find_first()` would also find it by label; the firmware does not depend on that.
- **The range cannot reach into `minvs`.** By construction: offset and size are not literals but
  `COREDUMP_OFFSET + COREDUMP_BYTES` and `MINVS_OFFSET - DEVICE_OFFSET`, with static assertions
  that the range is 0x3F3000 + 0x5000, ends exactly where `minvs` starts and is whole sectors. On
  the unit: the map first looks `coredump` up and registers nothing unless it is where the stock
  table has it (0x3E3000 + 0x10000), and the registration itself refuses any range that overlaps
  an entry of the table that is really on the unit, so on a table with `minvs` elsewhere the
  range is not registered at all. By check: `tools/storage_layout.py` computes the range as the
  gap between `coredump` and `minvs` in `partitions-stock.csv` and fails when the two are not
  neighbours or the name is a table entry; `tools/check-storage-access.py` evaluates the map's
  constants and fails when they are not that gap, when the registration or the erase below has
  any other argument, or when the registered pointer is set by anything else (21 mutations of the
  map are each caught); `tests/storage_map_test.c` runs the map against a model of the top of the
  flash, with ESP-IDF's overlap rule, and checks after every case that the bytes of `minvs` are
  untouched. `tools/verify-firmware.py` still requires the built partition table to be the stock
  table, entry for entry.
- **First use.** On a unit that never ran this firmware the range may hold anything. NVS could
  be left to deal with that: `Page::load()` marks a page corrupt when its first word is erased
  but the page is not, or when its header CRC is wrong, and `PageManager::activatePage()` erases
  a corrupt page when it is first needed. The map does not rely on that happening page by page.
  Before NVS is initialised it reads the first word of the five pages; if none carries a state
  NVS writes (active 0xFFFFFFFE, full 0xFFFFFFFC, being freed 0xFFFFFFF8) and the range is not
  entirely erased, it erases the whole range once (`esp_partition_erase_range()` on the
  registered partition). Before that erase it logs the first 16 bytes of the range and the CRC-32
  of all 0x5000 bytes, so that a unit's log records what was there; comparing the range with a
  full flash backup of the unit before the first installation is still the only way to know it. As soon as one page carries such a state the range is NVS's and is
  never erased by the map again, whatever else it holds: a damaged page is then the library's to
  recover, and a guess here could only destroy the factory record. An erase interrupted by a
  power cut leaves no NVS page, so it is repeated at the next start. A read error is reported and
  nothing is erased. All of these are cases of `tests/storage_map_test.c`. Not covered: a range
  that already holds valid NVS pages of some other origin is adopted as it is, and its entries
  count against the room below.
- What this erases on a real unit is unknown: nobody has read that range of a stock unit. The
  table gives it no owner, but if the stock firmware or the factory keeps something there, the
  first start of this image destroys it, and the range is then different should the unit return
  to the stock firmware. To be read out before the first installation (hardware campaign).
- If the range cannot be registered or initialised, `storage_map_init_matter()` reports it and
  Matter does not start, as with a missing factory record; UART service continues.

### How the Matter SDK finds its partitions

Verified in the pinned sources (`sdk-versions.json`):

- connectedhomeip takes four labels from Kconfig (`config/esp32/components/chip/Kconfig`, menu
  "Matter Manufacturing Options", default `"nvs"` each) through `CHIPDevicePlatformConfig.h`.
  `ConfigurationManagerImpl::Init()` calls `nvs_flash_init_partition()` on each of them;
  `ESP32Config::GetPartitionLabelByNamespace()` and `KeyValueStoreManagerImpl` then open
  namespaces with `nvs_open_from_partition(label, ...)`.
- esp-matter takes `CONFIG_ESP_MATTER_NVS_PART_NAME` (default `"nvs"`), calls
  `nvs_flash_init_partition()` on it in `esp_matter_nvs_init()` and opens `esp_matter_kvs` and
  `node` in it.
- A sixth label, `CONFIG_ESP_MATTER_BRIDGE_INFO_PART_NAME` (default `"nvs"`), belongs to
  esp-matter's bridge component, which this firmware does not use; it is left alone.
- All five point at partitions the application has already initialised: `chip-factory` at
  `devrec`, the registered range, the other four at `coredump`. `coredump` has subtype coredump,
  not nvs, so `nvs_flash_init_partition("coredump")` on its own would fail: its lookup
  (`nvs_partition_lookup.cpp`) only accepts subtype nvs. `storage_map_init_matter()` therefore
  finds the partition by type, subtype and label and calls `nvs_flash_init_partition_ptr()`
  before the Matter stack is created. From then on the lookups by label succeed, because
  `NVSPartitionManager::init_partition()` returns `ESP_OK` as soon as
  `lookup_storage_from_name()` finds a storage registered under that name, before it looks at the
  partition table, and `open_handle()`, `nvs_get_stats()` and `nvs_entry_find()` resolve the
  label the same way. The storage is registered under the partition's own label.
- `tools/verify-firmware.py` fails when the effective configuration of a build, the partition
  table it produced, the table in the repository and the layout's expected labels
  (`tools/storage_layout.py`) do not agree, or when any option names `minvs`.
  `tests/storage_layout_test.py` compiles the map and compares it with the same data.

`coredump` is not erased or formatted by this firmware. NVS treats a page that is neither empty
nor a valid NVS page as corrupt, keeps it out of use and erases it when it first needs it
(`Page::load()`, `PageManager::activatePage()`), so content the stock firmware left there does
not stop initialisation; it is overwritten page by page. If the partition is missing,
`storage_map_init_matter()` reports it and Matter does not start; UART service continues, as
with a factory record that cannot be made.

### MCU image store

`mimcu` is the manufacturer's partition for MCU images, and this firmware uses it for the same
purpose: `main/stm32_update_store.c` keeps three things there, uncompressed, for the update of
the STM32 ([MCU_UPDATE.md](MCU_UPDATE.md)). The store is linked only into the image for a
product whose MCU runs this project's firmware.

| Offset in `mimcu` | Size | Content |
|---|---:|---|
| 0x00000 | 0x1000 | Label: the words `MCUS` and the format number 1. It makes the partition this store's |
| 0x01000 | 0x1000 + 0x34000 | Slot `app`: the MCU firmware to offer. One header sector, then the slot image, at most the STM32's primary slot (0x34000); it exists only while the image's signature verifies with the key of the running ESP32 image ([MCU_UPDATE.md](MCU_UPDATE.md)) |
| 0x36000 | 0x1000 + 0x34000 | Slot `stock`: the backup of the unit's stock MCU firmware, in the same form |
| 0x6B000 | 0x1000 + 0x2000 | Slot `eeprom`: the backup of the EEPROM (FT24C64A, 8192 bytes) |
| 0x6E000 | 0x92000 | Not used |

A slot header is 52 bytes, little-endian: magic `MCUI`; format (16 bits) 1; kind (8 bits: 1 app,
2 stock, 3 eeprom) and a zero byte; length of the content; SHA-256 of the content; CRC of those
44 bytes; and the commit marker `CMIT`, which is erased flash until the slot is complete.

- **A slot exists** when the partition carries the label, the header is intact with the kind of
  its place and a length the slot takes, the marker is present, and the content read from flash
  has the digest of the header. A slot with an MCU image must in addition be a consistent slot
  image: the length and CRC of the stock bootloader's own header, a CRC that is not zero, a
  stack pointer in RAM and a reset vector inside the image
  ([rust-rewrite/IMAGE_FORMAT.md](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/IMAGE_FORMAT.md)). Anything else is an absent
  slot. Every use verifies the slot again; nothing is cached.
- **Writing** erases the header sector first, then the content sectors, writes the content, reads
  it back, and only then writes the header and, as a write of its own, the marker. A power cut
  at any instant leaves the slot absent, or complete with one of the two contents; the other
  slots and the label are not touched. `tests/stm32_update_store_test.c` cuts the power inside
  every write and every sector erase of a slot write, twelve ways each, on a model in which a
  torn write stops inside a byte and a torn erase leaves a sector in any state between.
- **Content the manufacturer left** is never read as an image: without the label no slot is
  looked at, and the label is not something another firmware writes by chance together with a
  matching header, marker and digest. Nothing is erased at start-up. The first write of any
  slot on a partition without the label erases the whole partition, once, and then writes the
  label; an interrupted erase is repeated by the next write. So a unit that never receives an
  MCU image keeps `mimcu` exactly as the manufacturer left it, and a unit that does has nothing
  of the manufacturer's left there to be mistaken for anything, by this firmware or by the stock
  one if the unit returns to it.
- **Access** is through three calls of the storage map, which find the partition by its own
  table entry and refuse every range outside it and every table that does not have `mimcu` at
  0x2E3000 with 1 MiB. `tools/check-storage-access.py` allows the flash write and erase behind
  those calls in the map alone, argument by argument, and the three calls in the store alone;
  `tools/storage_layout.py` reads the offsets above from `main/stm32_update_store.h` and checks
  them against the partition, in a host test and in the verification of every build.
- **Wear**: one erase of at most 53 sectors for every MCU image stored. The one-time erase of the
  partition takes the time of 256 sector erases; it runs inside a download job, never at
  start-up.

### `minvs` is never written

- One call reads it: `storage_map_stock_records_read()`, through a lookup of its own table entry,
  with offset and size inside the partition, for the migration in `main/wifi_broker_platform.cpp`
  alone. The map lists it with access `STORAGE_READ_ONLY`, and `storage_map_nvs_label()` returns a
  label only for NVS places, so no NVS call can be given it.
- `tools/check-storage-access.py`, run with the host tests (`tests/storage_access_test.py`),
  fails on: any call that writes or erases flash by partition or address (`esp_partition_write`,
  `esp_partition_erase_range`, `nvs_flash_erase*`, `esp_flash_write`, `esp_flash_erase_*` and
  their relatives) anywhere in `main/` and `components/`, with three exceptions that are matched
  argument by argument: the map registering and erasing the range above, the map writing and
  erasing `mimcu` for the MCU image store, and the boot health
  check rewriting one sector of `otadata` ([BOOT_HEALTH.md](BOOT_HEALTH.md)); a partition label,
  a partition lookup or an NVS initialisation outside the map; an NVS call that takes a partition
  label from anywhere but `storage_map_nvs_label()`; and, inside the map, any use of the `minvs`
  entry or of its subtype other than in the table. The test mutates the map nine ways for
  `minvs`, 21 ways for the registered range, 12 ways for the MCU image partition and the boot
  health check 14 ways, and expects each to be caught. It is a lint over the application's sources: it does not see through macros.
- `tests/storage_map_test.c` runs the map against a fake partition API and checks that
  initialisation touches `coredump` and the registered range alone, and that the raw calls for
  the MCU image store reach `mimcu` alone, up to its last byte and not one further.
- Not covered by a mechanical check: the SDK's own code. It reaches partitions through the five
  labels above, which the verifier checks. Updates go through the OTA API, which writes the
  partition it is handed; both callers hand it the result of
  `esp_ota_get_next_update_partition()`, an application slot.

### What `minvs` holds (for the migration, issue #24)

The stock firmware keeps its settings in `minvs` as an append-only log of records with no block
header; the log ends at the first word 0xFFFFFFFF. Each record:

| Offset | Size | Field |
|---|---|---|
| 0 | 2 | `55 AA` |
| 2 | 1 | `FF` live, `FE` superseded or deleted (the bit is cleared in place) |
| 3 | 1 | `FF` |
| 4 | 4 | CRC, little-endian |
| 8 | 2 | length of the value, little-endian; 0 for an empty value |
| 10 | 2 | object number, little-endian, the same for every record of a name |
| 12 | 1 | length of the name |
| 13 | 3 | `FF FF FF` |
| 16 | n | the name, `namespace.key`, without a terminating zero |
| 16 + n | length | the value |

The CRC is the reflected CRC-32 (polynomial 0xEDB88320) with an initial value of 0 and no final
XOR, over the name, then the value, then the 16-byte header with the CRC field as `FF FF FF FF`
and the flags as `FF`. A name's value is that of its last live record; a name with no live
record is deleted.

| Name | Value | This firmware's enrollment |
|---|---|---|
| `ot_config.psm_token` | the LAN token, 32 hexadecimal characters | `lan_token` |
| `ot_config.uid` | the account id in decimal, empty when unbound | `account_uid`; empty: no account and the Cloud off |
| `ot_config.gmt_offset` | seconds, decimal | `gmt_offset_seconds` |
| `ot_config.country_domain` | the Cloud region, 2 characters | `cloud_region`, if this image serves it |
| `network.ssid`, `network.password` | the network | the Wi-Fi broker's network |
| `network.wifi_country` | the radio country, 2 characters | checked against the region's |
| `ble.config` | 44 bytes; the first 12 are the Bluetooth registration | `ble_registration` |
| `ot_config.psm_model`, `ot_config.mcu_ver`, `ot_config.disable_local_restore`, `ble.info`, `ble.version`, `ble.event_rule` | the model, the MCU's version, a switch, Bluetooth state | not taken |

The DID, the key and the MAC are not in `minvs`; they are in the eFuses, where this firmware
reads them already. The `nvs` partition of the stock firmware holds the radio calibration and
the Wi-Fi driver's own copy of the network only. A migration reads `minvs` and never writes it:
the stock firmware, if the owner goes back to it, finds its settings as it left them.

**The migration** (`main/stock_records.c` reads the log, `load_stock()` in
`main/wifi_broker_platform.cpp` applies it). At the first start, when the broker has no journal
yet and no enrollment record was provisioned, the firmware reads `minvs`. It takes nothing unless
`ot_config.psm_model` is `zhimi.airpurifier.mb3`. Then:

- the LAN token, the Bluetooth registration and the offset from UTC as they are;
- the region, if this image serves it, with its radio country; otherwise the image's default;
- the account, and the Cloud switch on when the region is served and a token was found: a bound
  stock unit stays bound, with the token its Cloud knows;
- the network, unless the radio already holds one, and only if it is valid for the broker.

It writes the enrollment record first (`did` and `mac` from this chip's eFuses, the token, the
account, the switch, the region), then the journal; a cut in between makes the next start import
the same state from the record. A record that cannot be written, or a chip whose eFuse identity
does not validate, leaves the enrollment out and keeps the network only; settings that do not
form a valid state are not imported. A start that finds a journal never reads `minvs` again,
also after a factory reset (the journal's tombstone). A provisioned enrollment record wins over
`minvs`.

**Back to the stock firmware.** It finds `minvs` as it was at the installation: the network,
account and token it had then. What changed under this firmware (a new network, a factory reset
and its new token, a new owner through the Bluetooth LE set-up) does not go back with it.

## What a Matter factory reset erases

The firmware has one factory reset, reached two ways: the authenticated vendor command and the
`restore` line a stock MCU sends for its both-buttons gestures
([LIFECYCLE_RECOVERY.md](LIFECYCLE_RECOVERY.md)). Both end in
`ConfigurationMgr().InitiateFactoryReset()` (`main/matter_lifecycle.cpp`), and neither runs while
a new image is on trial. In the pinned,
patched `ConfigurationManagerImpl::DoFactoryReset()` that is, in order: the Wi-Fi broker hook
(draws a new LAN token, writes it into the Xiaomi enrollment record, then writes a journal
record with it and without WLAN credentials and the owner's Xiaomi binding),
`nvs_erase_all` on namespace `chip-config`,
`nvs_erase_all` on namespace `chip-counters`, `esp_wifi_restore()`, `nvs_erase_all` on namespace
`CHIP_KVS`, restart. Every erase is of one namespace; nothing erases a partition
(`nvs_flash_erase*` is not called on this path, in connectedhomeip's ESP32 platform or in
esp-matter). The application clears its schedules and region policy first.

| | Where |
|---|---|
| Erased: fabrics, operational keys, access control, groups, sessions, subscriptions, bindings, counters, fail-safe and regulatory configuration | namespaces `CHIP_KVS`, `chip-config`, `chip-counters` in `coredump` |
| Reset to defaults: Wi-Fi library settings | `nvs.net80211` in `nvs` |
| Rewritten without WLAN credentials and without what the owner bound: Wi-Fi broker journal. Cleared in it: SSID, password and the network settings; Xiaomi account id, Cloud switch, BLE registration, time offset (`wifi_broker::ForgetOwner()`) | `devrec` |
| Replaced in the journal: the LAN token, by 16 bytes from the hardware random number generator (`esp_fill_random()`), never all zero, never all 0xff, never the old token (`wifi_broker::RenewToken()`) | `devrec` |
| Kept in the journal: the Cloud region and the radio country | `devrec` |
| Kept: per-device factory record (`chip-factory`), with the passcode the unit drew ([FACTORY_DATA.md](FACTORY_DATA.md)) | `devrec` |
| Rewritten: Xiaomi enrollment record (`xiaomi`): `lan_token` set to the new token and read back, `account_uid` and `cloud_enabled` removed. Kept in it: `did`, `mac`, `region` | `devrec` |
| Kept, never written: the manufacturer's records | `minvs` |
| Kept: PHY calibration, `ota_identity`, `uart_guard`, fan calibration in `purifier`, the boot health record | `nvs` |
| Kept: esp-matter attribute values (`esp_matter_kvs`, `node`). They would be erased by `esp_matter::factory_reset()`, which the firmware does not call | `coredump` |

LAN and the Cloud client read the token from the journal. The enrollment record is imported into
the journal only when no journal exists, and the reset brings it in line as well, so neither the
old token nor the old owner's account can come back from it. Order: the record first, written and
read back, then the journal. A power cut between the two leaves the old token in use and the reset
not done (the namespaces are erased after the journal); the next reset draws again. A record that
cannot be written, or a generator that gives no usable token in four draws, restarts the unit
without touching the journal. A unit without an enrollment record has no token and gets none.
`tests/wifi_broker_platform_test.cpp`, "TokenRenewal": the new token differs from the old one and
is usable, survives a restart and a start without a journal, is what LAN is handed, and a request
made with the old token is refused.

The new token can be read only through Matter, by an administrator of a fabric
([LIFECYCLE_RECOVERY.md](LIFECYCLE_RECOVERY.md), "Learning the new token").

The factory record and the enrollment record are in a partition of which a factory reset touches
two records: the journal, which it rewrites, and the enrollment record, of which it rewrites the
token and removes the account. None of the three namespaces the reset clears is
there, so the unit's onboarding payload is the same after a factory reset as before
(`tests/factory_record_test.c` runs the three erases against the storage map and finds the record
untouched). What does erase the device records:

- the first-use erase described above, which runs only while the range holds no NVS page, that
  is before this firmware has ever stored anything there;
- an erase of the whole flash, or of that range, over the serial cable;
- nothing else in the firmware: no code path erases the range or a namespace in it, and the lint
  rejects any other erase call.

### MJSTG1 LAN token after reset

Starting with FULL 0.1.12, a factory reset that replaces a LAN token also
sets the byte `xiaomi/lan_private` to 1 in `devrec`. This indicates that
the device generated the token locally. The marker applies only when the
device record and the committed journal contain the same token. A missing
marker or an interrupted replacement preserves LAN access when the last
Matter fabric is removed.

A Xiaomi enrollment or a response to an authenticated LAN request clears
the marker. A discovery hello alone leaves it set. If updating the marker
fails, the running application still honors the confirmed owner.
[Last-fabric cleanup](../robot/docs/SOFTAP.md#removing-the-last-matter-fabric)
clears only the station in the two journal snapshots. It preserves the
enrollment and never rotates the token. The journal format and the 3H
reset policy are unchanged.

## Fabric limit

`CONFIG_MAX_FABRICS` (connectedhomeip, `config/esp32/components/chip/Kconfig`: range 5 to 255,
default 5; it becomes `CHIP_CONFIG_MAX_FABRICS` in `src/platform/ESP32/CHIPPlatformConfig.h`) is
now 8. connectedhomeip derives from it, without further options: the fabric table, 26 secure
sessions (3 per fabric + 2), 24 subscriptions and 72 + 72 subscription paths, 8 read handlers,
the session-resumption cache (24), the binding table (32), group message counters, the
update-provider list and the DNS-SD responder pool. `CONFIG_LWIP_IPV6_NUM_ADDRESSES` follows as
fabrics + 1 = 9. The DNS-SD implementation is connectedhomeip's own (`CONFIG_USE_MINIMAL_MDNS`),
so no service-count option of the ESP-IDF mDNS component is involved. Measured cost:
`docs/SIZE_BUDGET.md`.

The limit is a build-time table size. Whether the flash holds that many fabrics is the next
section.

## Sizing

`tools/nvs_sizing.py` is the model; `python3 tools/nvs_sizing.py` prints the tables below,
`--records typical|worst|system|device` lists every record with its size, count and evidence class.
`tests/nvs_sizing_test.py` pins the results. Evidence classes:

- **source**: read from the pinned sources: an NVS format constant, a key, a buffer size. For a
  variable-length record this is the largest size the code can store.
- **computed**: derived from source figures by a stated rule.
- **assumed**: what controllers typically do, or the footprint of a binary library. Needs a
  measurement on hardware.

### NVS accounting (source: ESP-IDF `nvs_flash`)

A page is 4096 bytes: a 32-byte header, a 32-byte entry-state bitmap and 126 entries of 32
bytes. An integer takes one entry. A string takes one entry plus its bytes (with terminator) in
32-byte steps and must fit one page. A blob takes one index entry and, per page it touches, one
chunk header entry plus its data in 32-byte steps; a blob of N bytes on one page is
2 + ceil(N / 32) entries. Every namespace costs one entry. One page is always kept free for
garbage collection, so a partition of P pages offers 126 x (P - 1) entries. Three rules cost room
beyond the live entries (computed):

- A value is replaced by writing the new copy first: the largest record must fit beside
  everything else.
- A blob is not started in the last 13 entries of a page unless it fits there, so a page can
  strand up to 13 entries until it is collected.
- The model therefore asks for live entries + largest record <= (126 - 13) x (P - 1).

**Checked against the implementation (CI, every build).** `tools/nvs-host-check.sh` compiles the
page, page-manager and storage sources of the pinned ESP-IDF on the host, unmodified, over a
partition held in memory that behaves like NOR flash, and replays the model's record sets through
them: twelve sets (1, 2, 4, 6 and 8 fabrics, typical and worst case with evenly spread
subscriptions, the system storage and the device records). For each, the number of entries and of
pages after a first fill must equal the model's exactly, and rewriting every value twenty times
in shuffled order must succeed on the number of pages the model asks for. Locally the smallest
partition that survives the rewrites is the model's figure in nine sets and one page less in
three (the worst-case sets of four, six and eight fabrics), so the headroom rule is tight, not
generous. This checks the accounting, not the record sizes, and not behaviour under power loss.

### Matter storage: `coredump` (16 pages, 1890 entries, 1695 less the largest record with headroom)

| Fabrics | Typical: entries | pages needed | Worst case: entries | pages needed |
|---:|---:|---:|---:|---:|
| 1 | 155 | 3 | 512 | 6 |
| 2 | 242 | 4 | 884 | 10 |
| 3 | 329 | 5 | 1256 | 13 |
| 4 | 417 | 5 | 1629 | 17 |
| 5 | 504 | 6 | 2002 | 20 |
| 6 | 591 | 7 | 2374 | 23 |
| 7 | 678 | 8 | 2747 | 27 |
| 8 | 766 | 8 | 3119 | 30 |

**Typical** (about 87 entries per fabric): root, intermediate and operational certificate of 260
bytes each, fabric metadata, the operational key, two access-control entries, the
identity-protection key set, two resumable sessions and two persisted subscriptions with one
attribute and one event path. Sizes of the key and session records are source; the certificate
size and the counts are assumed, so 672 of the 766 entries for eight fabrics rest on an
assumption.

**Worst case** (about 372 entries per fabric): every record at the largest size its code can
store and every per-fabric table full: three 400-byte certificates, four access-control entries
with four subjects and three targets, three group key sets, twenty groups with a key mapping and
an endpoint each, three sessions, three subscriptions sharing the path pools, four bindings; plus
the shared records (indexes, counters, update and time-zone state, legacy Wi-Fi keys during an
update). **This figure was 248 before; it was wrong.** esp-matter creates its own group store,
for (`CONFIG_ESP_MATTER_MAX_DYNAMIC_ENDPOINT_COUNT` - 1) x
`CONFIG_MAX_GROUPS_PER_FABRIC_PER_ENDPOINT` = 20 groups per fabric, not for the 4 of
connectedhomeip's own option (`esp_matter_core.cpp`), and that store allows as many key mappings
as groups. In the other direction the group records are now counted at the size of their fields
(a group 36 bytes, an endpoint 10, a key mapping 14; computed by walking
`GroupDataProviderImpl.cpp`) instead of the 128-byte buffer they are encoded in, and three
records that this build cannot write are gone from the set (the access-control extension, which
is compiled out, and the trusted time source and default NTP server, whose features are not
enabled). Of the 3119 entries for eight fabrics 1187 rest on source figures alone, 1871 are
computed and 61 assumed (the allowance for attributes of code-driven clusters and the presence of
a few configuration keys). The record set spreads the subscription path pools evenly over the
subscriptions; a single subscription may instead hold every path (4242 bytes, 136 entries with
eight fabrics), and the pages-needed column keeps room to rewrite that record.

**Conclusion.** Eight typical fabrics need 8 of the 16 pages. Fabrics that fill every table to
its limit do not fit beyond the third. The owner accepted on 2026-11-28, on the earlier figure of
five, that the partition is not enlarged and the fabric limit stays at eight; the decision now
has less under it than it was taken on, and is the owner's to confirm. What the firmware does
when room becomes short no longer depends on it: the next section.

**The image built with the MIIO extensions** ([AUTO_CURVE.md](AUTO_CURVE.md), "Matter endpoints") has 13
endpoints, and esp-matter sizes its group store by the endpoint count: 12 times the 4 groups per
endpoint CHIP requires at least, so 48 groups per fabric instead of 20. Groups is on three
endpoints (EP1, EP8, EP9), so a group can carry three endpoint records, and Scenes
Management is on EP8 and EP9: per endpoint at most 16 scenes, 7 of them per fabric, each up to
256 bytes (`CHIP_CONFIG_SCENES_MAX_SERIALIZED_SCENE_SIZE_BYTES`), with a 128-byte scene record
per fabric and endpoint. Typical fabrics store none of it and are unchanged. At the worst case:

| Fabrics | 1 | 2 | 3 | 4 | 8 |
|---|---:|---:|---:|---:|---:|
| Entries, MIIO-only image | 512 | 884 | 1256 | 1629 | 3119 |
| Entries, image built with the MIIO extensions | 1238 | 2330 | 3322 | 4275 | 8085 |

In the image with the MIIO extensions only one fabric that fills every table fits. The gate below
admits 8 typical fabrics in both images, and at their worst case 4 in the MIIO-only image and 2
in the image with the extensions (`python3 tools/nvs_sizing.py --ext`). A store sized for the three endpoints that have
Groups (12 groups per fabric) would need a change to esp-matter; it is not made. The scene
records are refusable writes like any other of a fabric's tables.

### The Matter store never runs out of space

**The invariant.** Matter's NVS partition is never allowed to run out of space. A write that
can be refused is refused before it is attempted whenever it would use the reserve; a write that
cannot be refused always finds the reserve available. The gate runs in front of Matter's writes
on real 3H units (2026-12-11); the rule itself is tested on the host over the NVS sources of the
pinned ESP-IDF, and the paths of the SDK were read, not exercised.

#### The gate

Every writer of the partition stores through the C interface of ESP-IDF's `nvs_flash`:
connectedhomeip's key-value store (`KeyValueStoreManagerImpl::_Put`, `nvs_set_blob`), its
configuration and counters (`ESP32Config`, `nvs_set_u32`, `_u64`, `_str`, `_blob`) and
esp-matter's attribute store (`esp_matter_nvs.cpp`, the integer setters and `nvs_set_blob`).
Nothing else stores there: Matter has `coredump` to itself. **The linker redirects that interface
to `main/matter_store_gate.c`** (`-Wl,--wrap`, `main/CMakeLists.txt`): the ten functions that
store a value, and `nvs_open`, `nvs_open_from_partition` and `nvs_close`, through which the gate
knows the partition and namespace of a handle.

Why there and not in an interface of the SDK: there is no single one. The storage delegate that
is handed to the server covers the key-value store but not the configuration, the counters or
esp-matter's own namespace; the classes behind the first two are selected at build time and
cannot be replaced by an application. A hook in each would have meant patches to four files of
two SDKs. The redirection needs no change to either SDK and leaves no writer out. The one way
around it would be the C++ handle classes of `nvs_flash`, which nothing in connectedhomeip's
ESP32 platform, in esp-matter or in the ESP-IDF components outside `nvs_flash` itself uses to
store (searched in the pinned sources; the Wi-Fi library is binary and reaches NVS through the C
functions of `esp_adapter.c`). `tools/verify-firmware.py` requires the wrapper of every one of
the thirteen functions that is in the image, and that the build redirects exactly those the gate
implements.

What the gate does with a write to Matter's partition (a write to any other partition goes
straight through):

1. It takes a mutex, so that weighing a write and carrying it out are one step for every task.
2. It reads the statistics of the partition (`nvs_get_stats()`): the counters NVS keeps per page
   in RAM, summed over the pages; no flash access. For a write that can be refused it also looks
   the present value up (`nvs_get_blob()` or `nvs_find_key()` without a buffer: a lookup in the
   hash list NVS keeps in RAM and the read of one 32-byte entry), to know what the write replaces.
3. It classes the write by namespace and key and applies the rule of `main/matter_store_rule.c`.
4. A refused write returns `ESP_ERR_NVS_NOT_ENOUGH_SPACE`, the error NVS itself returns when it
   is full, and NVS has not been called. Every caller already handles that error; it now arrives
   while the reserve is whole.

The gate allocates nothing. Its state is a table of sixteen open handles, a mutex and three
counters (refused writes; must-succeed writes that found less than the floor; handles the table
had no slot for), 0.3 kB of static memory. Sixteen is more than are open at once: the SDKs open a
handle per operation. A handle the table cannot hold would be written through unweighed; the
counter exists so that the host test can require it to stay zero and the firmware can log it.
Cost per write: the two reads above and a classification of the key, against the flash
programming the write itself needs.

#### Classes of writers

Classes: **must** (never refused: the reserve exists for it); **commit** (the commit marker:
refused unless a whole commit has room); **strict** (refused when it would grow into the
reserve); **chain** (a later record of an operation whose first record was strict and was
admitted: may use part of the reserve that is kept for exactly this, so that an operation is
refused at its first record or not at all). Evidence as in the sizing: source (read in the
pinned sources: who writes, the bound, the error path), computed, assumed. "Entries" is the most
the family occupies; for a must family that is what the reserve provides.

| Family (namespace `CHIP_KVS` unless named) | Written by | Bound | Class | Why | Entries |
|---|---|---|---|---|---:|
| Namespaces; `chip-counters`: `reboot-count`, `total-hours`; `chip-config`: `unique-id` | the stack, at its first start; `reboot-count` at every start | integers, a 16-character string | must | a failed `reboot-count` fails `InitChipStack` (source) | 9, records of the first start |
| `g/gcc`, `g/gdc` group counters; `g/im/ec` event counter | the stack, at every start (and when a window of numbers is used up) | 4, 4 and 8 bytes | must | a failure fails `Server::Init`, which esp-matter only logs: the server is left half initialised (source) | 9, first start |
| `g/lkgt` last known good time | the stack: first start, a newer image, a commit | 18 bytes | must | harmless when it fails, small, and part of every commit (source) | 3, first start |
| `g/sum` subscription count | the stack, at every start | 2 bytes | must | a failure leaves `esp_matter::start()` waiting for ever (source); it is deleted with the last stored subscription and written again at the next start | 3 |
| `g/fidx` fabric index | commit of an added fabric, removal of a fabric, recovery of an interrupted commit | 28 bytes | must | after a removal it must be rewritten; with a commit marker present a failure at start-up fails `FabricTable::Init` (source) | 3 |
| `g/fs/c` commit marker | the first write of a commit | 36 bytes | commit | with the project's SDK patch a refused marker ends the commit before anything changed (source) | 4 |
| `f/<i>/n`, `i`, `r` certificates, `m` metadata, `o` operational key | commit of AddNOC or UpdateNOC; `m` also UpdateFabricLabel | 400, 44, 109 bytes | must, behind an admission | a failure in a commit deletes the fabric, also on an update (source); the room is established before the commit starts | 55 per commit |
| `f/<i>/ac/0/<n>` access control | AddNOC (the administrator's entry), a write of the ACL attribute | 103 bytes, 4 per fabric | must | the listener that stores an entry returns nothing: the controller is told success while flash keeps the old list (source) | 24 per fabric |
| `chip-config`: `reg-location`, `country-code` | SetRegulatoryConfig, a write of Location | an integer, a 2-character string | must | small and bounded; the error would reach the controller (source) | 3 |
| `esp_matter_kvs`: attributes with non-volatile storage, `min_uu_ep_id` | esp-matter, when the MCU reports OnOff or the mode, and once at the first start | integers | must | esp-matter discards the result of the store (source) | 7 (computed: three are written by this product) |
| `g/sri` session index | after a session's state and link; at eviction and at fabric removal as a smaller replacement | 486 bytes (buffer), 366 encoded (computed) | chain | a refusal after the state was stored leaves a record nothing reclaims; at eviction it would make the SDK write past an array (source) | up to 32 while replaced |
| `g/s/<id>` session link (hashed key) | after a session's state | 19 bytes | chain | as above | 3 each |
| `f/<i>/s/<node>` session state (hashed key) | a CASE session being established | 74 bytes | strict | first record of the operation; the session is established without it (source) | 5 each, 24 cached |
| `g/su/<n>` stored subscription | a subscription being established or resumed | up to 4242 bytes | strict | logged; the live subscription is unaffected (source) | up to 149 each, 24 |
| `f/<i>/k/<n>` group key set | AddNOC (the identity-protection key), KeySetWrite | 128 bytes (buffer), 3 per fabric | strict | first record; the command fails (source). For AddNOC the room is established by the admission | 6 each |
| `f/<i>/g` group data of a fabric, `g/gfl` fabric list | after a key set, a group, a key mapping; at removal as replacements | 30 bytes (computed), 32 | chain | a refusal after the first record leaves the lists inconsistent (source) | 3 each |
| `f/<i>/g/<g>/e/<e>` endpoint of a group | AddGroup | 10 bytes (computed) | strict (its key stays under the 16 characters from which connectedhomeip hashes a key: endpoints here are single digits) | first record (source) | 3 each, 20 per fabric |
| `f/<i>/g/<g>` group | after the endpoint of a new group; as replacement of a neighbour | 36 bytes (computed) | chain | as for the group data | 4 each, 20 per fabric |
| `f/<i>/gk/<n>` group key mapping | a write of GroupKeyMap | 14 bytes (computed) | strict | first record (source) | 3 each, 20 per fabric |
| `g/bt/<n>` binding, `g/bt` binding list | a write of the Binding attribute | 44 and 15 bytes, 32 bindings | strict; the list chain | adding rolls back cleanly on either write (source) | 4 each |
| `g/a/...` attributes of code-driven clusters (node label, fan mode) | a controller's write; the fan mode also from device feedback | up to 33 bytes | strict | error to the controller, or logged (source) | 3 to 4 each |
| `g/ts/tz`, `g/ts/dsto` time zone | SetTimeZone, SetDSTOffset, a default at start-up | 182 and 70 bytes | strict | error to the controller; ignored at start-up (source) | 8 and 5 |
| `g/o/dp` update providers, `g/o/cp`, `ut`, `us`, `tv` update state | a write of DefaultOTAProviders; the requestor during an update | 154 bytes; up to 32 | strict | logged or returned; no state was found in which a refusal leaves an update stuck (source) | 7; 3 each |
| `f/<i>/vvsc`, `vvs` | SetVIDVerificationStatement | 400 and 85 bytes | strict | error to the controller (source) | 15 and 5 |
| Any other key of `CHIP_KVS` | | | strict | whatever is added later is refusable until someone classes it | |
| A namespace of the partition that is not Matter's | none is expected: nothing else stores in `coredump` | | must | not Matter's to refuse | |

Not written in this build, and therefore not classed (source): the fail-safe marker and the
breadcrumb (RAM only), `wifi-ssid` and `wifi-pass` (the application's own network driver reads
and deletes them), ICD, scenes, user labels, terms and conditions, the access-control extension,
the trusted time source and the default NTP server.

The limits the table rests on are checked where they are defined: Kconfig values in the
effective configuration by `tools/verify-firmware.py` (`CONFIG_MAX_FABRICS`, the group limits,
persisted subscriptions, and that ICD, the rotating device identifier and NVS encryption stay
off), the SDK's C macros by static assertions in `main/matter_lifecycle.cpp` (fabrics,
subscriptions, access-control entries, subjects and targets, the certificate size, the session
cache, no access-control extension). A change of one of them that makes a must family larger
stops the build until the reserve has been computed again.

#### The reserve

In entries that `nvs_get_stats()` reports as available, for a partition of P pages
(`tools/nvs_sizing.py` derives each figure; `tests/nvs_sizing_test.py` keeps
`main/matter_store_rule.h` equal to it):

| Part | Entries | Derivation |
|---|---:|---|
| Floor | 13 x (P - 1) + 32 = **227** (16 pages) | with this much available NVS is certain to place any record a must write stores, however the unused entries are spread: a blob of up to 400 bytes is written whole and needs one page with 14 unused entries, which 196 available guarantee on 15 pages (garbage collection hands out the page with the most); the largest record the stack replaces for itself, the session index at its 486-byte buffer, may be split and needs its 18 entries, a chunk header for each further page (14) and one page to start in |
| Records the stack may still create | **20** | fabric index 3, commit marker 4, subscription count 3, esp-matter's attributes 7, regulatory location and country code 3. The 21 entries of the first start are not reserved: the stack writes them on a store that holds nothing else of Matter and only replaces them afterwards |
| Later records of an admitted operation | **24** | the largest is a session: its link, 3, and the index when it first passes 400 bytes and is from then on charged for being split, 14 |
| One commit | **55** | three certificates of 400 bytes (15 each), metadata (4), operational key (6) |
| Access control | **24 per fabric** | four entries of 103 bytes |
| **Reserve** | **326 + 24 per fabric** | 350 with one fabric, 518 with eight |

The rule, with A the available entries, `cost` the entries of the new value (for a blob over 400
bytes with a chunk header per further page) and `growth` its cost less that of the value it
replaces:

- must: proceeds.
- any other write: refused when A is below what guarantees its placement. So a write that can be
  refused is never started unless NVS is certain to finish it: the old value of a blob is not
  lost to a replacement that fails half-way (hazard 3 below, a defect of ESP-IDF 5.5).
- strict: admitted when it does not grow, or when A - growth >= reserve.
- chain: the same with the reserve less 8 (the link of a session, recognised as a small record
  under a hashed key) or less 24 (indexes, heads and groups).
- commit marker: admitted when A >= floor + 20 + 55.

Why the stack's own writes then always find room: refusable writes stop at the reserve less the
24 of the chains. Below that are the floor, the 20 entries the stack may still create, the 55 of
a commit and 24 per fabric of access control; every must family draws only on its own part, so
A never falls below the floor, and with the floor available every must record can be placed.
What is spent of a part is not given back to refusable writes: entries of access control that
are already stored are counted twice, once as used and once in the reserve. That is the price of
a rule that needs no bookkeeping, about 8 entries per typical fabric.

#### Fabrics are admitted by the room that remains

- **AddNOC** is admitted when A >= 73 + reserve with the new fabric counted + 32 per fabric
  that would then exist. 73: everything AddNOC and its commit write besides the access-control
  entry (the commit, and the identity-protection key set with the fabric's group data and the
  fabric list at their 128-byte buffer). 32: what a typical fabric stores after it was
  commissioned (a second access-control entry, two sessions, two subscriptions), asked for every
  fabric, old and new, without regard to what the old ones have already stored. That is the
  conservative side of the owner's rule, "if exactly five fit, stop at four": a fabric is not
  admitted into room in which it, or the fabrics before it, could then store nothing. The
  allowance is a matter of usefulness only: later writes are still weighed one by one, so the
  invariant does not depend on it.
- **UpdateNOC** is admitted when A >= floor + 20 + 55 + what access control may still take (24
  per fabric less what its entries occupy now, which the hook reads): the part of the reserve
  that is kept for one commit must be whole. The commit replaces the key and two certificates
  beside their old copies and may come out up to 36 entries larger; if it does, the next update
  is refused until room exists. An update that does not grow is admitted again and again.
- The test of the commit marker and the hook at CommissioningComplete
  (`threeh_wifi_prepare_complete()`) repeat the commit test at the last points where a refusal
  is clean.
- The number of fabrics the rule reserves for is the fabric table's: counted on flash before
  the stack starts (the metadata records), and told to the rule once the stack runs, at AddNOC,
  at CommissioningComplete, at a removal and when the fail-safe expires.

| 16 pages | Typical fabrics | Fabrics with every table full |
|---|---:|---:|
| Available when the eighth (typical) or fifth (worst) asks | 1212 | 261 |
| Needed | 73 + 518 + 256 = 847 | 73 + 446 + 160 = 679 |
| **Fabrics admitted** | **8** | **4** |

With every table full four fabrics are admitted, one more than fit at that size: the fourth is
admitted while there is room for what it needs to work, and of what the four then try to store
some is refused (in the host test, 9 of their 208 operations after commissioning).

What the other side sees:

| Request | Answer when refused | State |
|---|---|---|
| AddNOC | NOCResponse with status `TableFull` (5) | nothing was added; the fail-safe stays armed and can be disarmed |
| UpdateNOC | status `RESOURCE_EXHAUSTED` (0x89) | the fabric keeps its credentials |
| CommissioningComplete (should the room have gone since) | `Failure` | the fail-safe expires and reverts: an added fabric disappears, an updated one keeps its identity |
| OpenCommissioningWindow, OpenBasicCommissioningWindow (Administrator Commissioning) | cluster status `Busy` (2) | no window |
| A window asked for with the vendor command | not opened; the lifecycle result is "failed" | |
| A write or command that stores a strict record (group, key set, key mapping, binding, node label, time zone, update providers) | the status the SDK gives when that store fails, as it would on a full store: generally `Failure` | as before the request, with the exceptions listed under "Not proven" |
| A session or subscription that would be stored | nothing: it works, and is not resumable after a restart | |

The window a unit without a fabric opens by itself at start-up, and after its last fabric was
removed, is not held back: in the pinned SDK a refusal there fails `Server::Init`. A commissioner
that tries is answered `TableFull`.

#### Start-up

With the invariant in force the store is never found full. The host test loses power before
and during every flash operation of a stretch of work at the point of refusal (admitted and
refused writes, must writes with the garbage collection they cause, updates, a removal): about
3700 points on the 16 pages. After each the store opens, the
stack's start-up writes succeed and the floor is available; power loss only ever leaves a
duplicate or a half-written record, which NVS removes at the next start.

A store that a build without the gate filled is the one case that can be below the reserve.
Before the stack starts, `matter_storage_prepare_start()` looks:

- at or above the reserve: nothing to do;
- below the reserve: reported in the log. The stack starts; the gate refuses what would grow
  until room exists; what exists keeps working and can be replaced in place;
- below the floor plus the stack's own 20 entries, where its start-up writes are no longer sure
  of room: the stored subscriptions (`g/su/0` to `g/su/17`) are erased. They are the one family
  that is large, that the stack starts without and that controllers establish again by
  themselves. A store that is still short after that is the residual case under "Not proven".

What frees room afterwards: removing a fabric; a controller removing groups, bindings or
access-control entries; sessions and subscriptions that end.

**Removing a fabric needs no room that the removal does not free.** `FabricTable::Delete()`
erases the fabric's metadata, key and certificates before it writes anything, and an erase needs
no room. The writes that follow are the fabric index (must, 3 entries), and in the delegates
replacements that do not grow: the session index, the group data of the fabric and of its
neighbour in the list, the fabric list, the links of bindings, the update providers. On the host
a store filled to the last entry without the gate has a fabric removed: its records are gone,
the fabric index is rewritten from the room the erases freed, and the next start finds room for
the stack. At the point of refusal with the gate, every write of a removal succeeds.

#### No state of the Matter store needs a serial cable

With the gate, on a store that has only ever been written through it, the states that needed a
cable cannot arise: the store is not filled, so the stack starts; a commit that could run out of
room is not begun, so an update cannot delete its fabric; a refusable write that NVS might not
finish is not started. A store filled by an earlier build starts as described above. The
statement rests on these assumptions, none of them exercised on hardware:

1. NVS on a unit behaves as its sources do on the host: the accounting of `nvs_get_stats()`,
   garbage collection, and recovery after power loss as swept there.
2. Every writer of the partition goes through the C interface of `nvs_flash` (searched in the
   pinned sources; the Wi-Fi library is binary).
3. The bounds in the table of classes: sizes marked source are the code's own constants; the
   sizes of the group records, the encoded session index and esp-matter's count of stored
   attributes are computed. The rule holds for group records up to 64 and 32 bytes.
4. Records of the stack's first start are written while the store holds little else, and are
   only replaced afterwards. True for an erased partition and after a factory reset, which
   erases Matter's namespaces whole.
5. The error paths read in the SDK: that each strict write returns its error or only logs, and
   that a chain write is preceded by the strict write of the table.
6. At most sixteen read-write handles are open on the partition at once.
7. Nothing but Matter stores in `coredump`: the application's only handles on it are the
   guard's own, on `CHIP_KVS`. A write there in any other namespace would be classed "must" and
   pass unweighed.

#### A blob replacement and power loss

Closed by a one-line correction of the pinned NVS. ESP-IDF v6.0.3 (`sdk-versions.json`) can lose a blob at one instant of its
replacement, however much room there is. A blob is replaced by writing the data of the new
version, then its index entry, then erasing the old version. If power is lost after the last
data entry was marked written and before the index entry is begun, and the old version's data
is on the same page, the next start takes the new data for a duplicate of the old:
`Page::mLoadEntryTable()` looks the last item of the page up by namespace, type and key without
its chunk number, finds the old data first and erases it; the old index, whose data is gone,
and the new data, which has no index, are then discarded. Every replaced blob of the partition
was exposed, the fabric index (at every added or removed fabric) and the counters written at
every start among them; a lost fabric index makes the fabric table come up empty while the
fabrics' records stay on flash. **The correction:** the firmware compiles ESP-IDF's
`nvs_page.cpp` with the chunk number passed to that lookup (`findItem(item.nsIndex,
item.datatype, item.key, findItemIndex, dupItem, item.chunkIndex)`), generated at build time
by `tools/nvs_page_fix.cmake` from the SDK's own file, which is not edited; the build stops if
the line is not found exactly once, so that an ESP-IDF update is looked at again. A real
duplicate of the same chunk is still found and erased. **Tests, kept apart:** the acceptance
(`ReplacementWindow` in `tools/nvs-host-check/nvs_store_gate.cpp`, over the corrected page the
firmware compiles) requires that power lost before or during any of the flash operations of a
replacement leaves the old or the new value, and the power-loss sweep near the floor now fails
on a lost certificate instead of counting it; the characterization (the same program built with
`-DNVS_PAGE_AS_PINNED` over ESP-IDF's own page, `tests/nvs_sizing_test.py`
`PinnedPageTest`) requires that exactly one instant loses the value there, so that a change of
ESP-IDF that closes or moves the defect is noticed. Not run on a unit: the correction changes
only which entry a start-up erases, on the host implementation the firmware links.

#### Not proven, and what would close it

- **Replace-all writes of the SDK delete before they write.** A write of GroupKeyMap, of the
  Binding list or of DefaultOTAProviders removes the fabric's old entries first and then stores
  the new ones. Rewriting a list at the same size needs no room the removal did not free; a
  longer list that is refused part-way leaves the old entries gone and the new list incomplete,
  and the controller is told. For this product that can cost the binding to an air-quality
  source until the controller writes it again. Closing it needs the room to be established
  before the first deletion, in the three cluster handlers.
- **The SDK's own faults on a refused later write** are avoided by never refusing one after an
  admitted first record, which holds while the store honours the invariant. On a store found
  below its floor (an earlier build) a replacement the stack needs can itself be refused or
  fail: the session index at eviction (the SDK then writes one element past an array,
  `DefaultSessionResumptionStorage.cpp`), a link of the group or binding lists at removal (the
  record stays, linked to a fabric that is gone). Shedding the subscriptions at start-up is what
  is done about it; nothing more.
- **`Server::Init` failing is not noticed**: esp-matter logs it and reports a successful start.
  With the gate its start-up writes do not fail for room; for any other cause the finding
  stands.
- **A fabric's count in the rule can lag**: it is refreshed on events of the stack; if one is
  lost, the reserve is that of the last known number until the next one.

### What the SDK does when a write finds no room

Why the gate exists. Traced in the pinned connectedhomeip, esp-matter and ESP-IDF, by reading;
nothing was run on a unit. With the gate none of these writes reaches a full store: the table
says what the callers do with the error the gate returns in its place, and what they would do
without it.

A write that finds no room fails with `ESP_ERR_NVS_NOT_ENOUGH_SPACE`.
`KeyValueStoreManagerImpl::_Put()` returns it as a platform error without retry. NVS writes the
new copy of a value before it removes the old one (`Storage::writeItem()`), so a write that fails
before anything was written leaves the old value in place. What the callers do with the error:

| Write | On failure | Existing fabrics |
|---|---|---|
| AddNOC, before the commit: identity-protection key set and group fabric record (`GroupDataProviderImpl::SetKeySet`) | AddNOC answers with a NOC status (the default mapping, `InvalidNOC`); the pending certificates, the group data and the access-control entries of the new fabric are reverted | untouched |
| AddNOC, before the commit: the administrator's access-control entry (`DefaultAclStorage`, a listener that returns nothing) | **Not reported.** The error is logged and AddNOC succeeds; the entry exists in RAM only. If the commit then succeeds, the new fabric has no access-control entry after the next restart | untouched |
| Commit of an added fabric (`FabricTable::CommitPendingFabricData`: commit marker, metadata, operational key, certificates, last known good time, fabric index) | CommissioningComplete answers `Failure`. With the project's SDK patch a failed marker write returns before anything else is changed; a later failure deletes the fabric being added and reverts. The fail-safe stays armed and its expiry cleans up | untouched: `FabricTable::Delete()` removes the keys of that fabric index only |
| Commit of an **UpdateNOC** | The same code: "Blow-away everything if we got past any storage, even on Update". **The fabric that was being updated is deleted**, with its access control, groups and sessions. This is the SDK's stated behaviour, not specific to a full store, and the patch keeps it | **the updated fabric is lost** |
| Session resumption, subscription persistence | Logged. The session works; it is not resumable after a restart. The resumption store drops its oldest entry first | untouched |
| Counters and attributes at run time (`PersistedCounter::Advance`, esp-matter attribute store) | The error is returned or ignored; no abort was found on these paths | untouched |
| Start-up: reboot count in `chip-counters` (`ConfigurationManagerImpl::Init`), subscription count (`SimpleSubscriptionResumptionStorage::Init`), event and group message counters (`Server::Init`) | Each start writes them. If the reboot count cannot be written, the Matter stack does not start: `esp_matter::start()` fails, the firmware logs it and keeps serving the UART without Matter. If the subscription count cannot be written, `esp_matter::start()` never returns. If a counter cannot be written, `Server::Init` fails, which esp-matter logs while reporting a successful start | on flash, untouched; not served while Matter is down |

Two hazards for fabrics that already exist followed from this, and one from ESP-IDF itself; the
gate is what removes them:

1. **An UpdateNOC into a full store deletes that fabric.** Rewriting the operational key and two
   certificates needs up to 36 free entries beside the old copies.
2. **A store that is full to the last entry stops Matter at the next start**, and nothing can be
   removed remotely once Matter is down: no reset command reaches the unit except over UART
   (a stock MCU's `restore`, a factory reset since 2026-12-03; before, it only opened a
   commissioning window). Without the gate, recovery was then by serial cable; with it the store is not filled, and one filled by an earlier build
   has room made at start-up ("Start-up" above).
3. **NVS lost the old value of a blob whose replacement failed half-way, up to ESP-IDF 5.5.**
   When a chunk of the new version was already written and the next step found no page,
   `Storage::writeMultiPageBlob()` cleaned up by chunk numbers counted from zero instead of from
   the new version's base, so the old data could be erased and the value lost. The pinned
   ESP-IDF 6 keeps the old value: `tools/nvs-host-check/nvs_replace_failure.cpp`, run by CI with
   the sizing check, replaces a 64-byte blob by an 800-byte one on a full three-page partition,
   gets `ESP_ERR_NVS_NOT_ENOUGH_SPACE` and reads the 64 bytes back; with room for both copies the
   replacement succeeds. The gate keeps its rule (a refusable write is not started without the
   room that guarantees NVS finishes it), which no longer depends on this defect. A second defect
   of the same code, which room does not avoid, is under "Not proven" above.

### System storage: `nvs` (4 pages, 378 entries, 277 with headroom)

| Content | Entries | Evidence |
|---|---:|---|
| PHY calibration: `cal_data` (1904 bytes), `cal_mac`, `cal_version` | 66 | source |
| Wi-Fi library, `nvs.net80211` | 100 | assumed: the library is binary; about 50 keys including a 700-byte access point list. Plausible range 60 to 130 |
| `ota_identity`, `uart_guard`, `purifier` | 19 | source and computed; the `purifier` sizes are assumed |
| Boot health record, and the identifier of the stock image recorded at the first start | 6 | source |
| The Auto curve state, `autocurve`: two records of 88 characters and the one-time key `su_skip` of at most 31 ([AUTO_CURVE.md](AUTO_CURVE.md)); images with the MIIO extensions only, counted for all | 11 | source |
| Seven namespaces | 7 | source |
| **Total** | **209** | |
| Room with headroom (277) less the total | **68** | |

**Conclusion: it holds its content with margin.** 209 entries against the 277 that leave room to
rewrite the largest record (the 62 entries of the PHY calibration), a margin of 68; at the top of
the plausible range of the Wi-Fi library the margin is 38. The journal's floor no longer applies
here. 113 of the 209 entries rest on an assumption, 100 of them the footprint of the Wi-Fi
library. Not counted, because unknown: what the stock firmware left in `nvs`. Those records
occupy entries until a later stage imports and removes them; if they fill the partition, NVS
initialisation or the first write fails, and a newly installed image then does not become healthy
and gives the unit back ([BOOT_HEALTH.md](BOOT_HEALTH.md)).

### Device records: the registered range (5 pages, 504 entries)

| Content | Entries | Evidence |
|---|---:|---|
| Wi-Fi broker journal | 18 | source |
| Xiaomi enrollment record, with its optional region | 10 | source |
| Three namespaces | 3 | source |
| **Factory record the unit draws itself** ([FACTORY_DATA.md](FACTORY_DATA.md)): the seal (164 bytes, 8 entries), the verifier as text (6), the salt and the unique id (3 each), serial number, vendor name, product name and hardware version text (2 each), five integers | **33** | source: every key `main/factory_record.c` writes, at its size; a test compares the list with that file |
| **While the owner's request for a new record is carried out** ([FACTORY_DATA.md](FACTORY_DATA.md), "Replacing the record"): the new seal beside the old one (8) and the request (1); both are removed when the new seal is the record | **9** | source, as above |
| **Total, at that peak** | **73** | |

| Floor | Entries allowed | Margin |
|---|---:|---:|
| Room to rewrite the largest record (four usable pages less 13 stranded entries each, less the record) | 434 | 361 |
| The journal's own floor: 146 entries available beyond the reserved page (`NvsStorage::kRequiredAvailableEntries`), that is at most 358 used | 358 | 285 |

**Conclusion: both floors are met with more than two pages (252 entries) to spare.** The journal
can be written at the first commissioning, at a change of credentials and at a factory reset.
None of the 73 entries rests on an assumption. Creating the record replaces no
value, and a start with a complete record writes nothing, so the record adds no wear; a renewal
the owner asks for writes two seals and removes two keys.

## Return to the stock firmware, emulated (2026-12-07)

The stock firmware 2.0.8 was started in an ESP32 emulator on a flash copy of a stock unit, after
this firmware had run on it (three starts, then boot health selected the stock slot), with a
made-up eFuse identity. The emulator has no radio: both firmwares stop at their Bluetooth or
Wi-Fi start, so what follows covers the start, not a working unit.

| Partition | What the stock firmware did |
|---|---|
| `nvs` | Its NVS library predates the format version ESP-IDF 6 writes. Its first start reports `ESP_ERR_NVS_NEW_VERSION_FOUND`, erases the whole partition and starts over with its own Wi-Fi library keys. Lost with it: `ota_identity`, `uart_guard`, the fan calibration in `purifier`, the boot health record, the PHY calibration |
| `minvs` | Read, not written: it came back with the region, the radio country and the network it had (station mode, provisioned), the token and the binding as before the installation |
| `devrec` (0x3F3000 + 0x5000) | Untouched over 11 starts |
| `coredump` | Untouched at a start. On a panic it writes a core dump over the first sectors (three here), with no message on the console. The Matter storage there is then partly overwritten |
| `mimcu`, `test`, `phy_init`, `otadata` | Untouched |

Started again afterwards (another slot selection), this firmware read the journal and the
enrollment record in `devrec`, rebuilt its namespaces in `nvs`, and wrote around the core dump in
`coredump`: NVS leaves those pages as they are, so they stay out of the store's capacity until
the partition is erased. A crash of the stock firmware therefore costs the fabrics and up to that
many pages of Matter storage, if the unit is installed again.

## What remains unverified on hardware

On real 3H units (2026-12-11) the image was installed from the stock firmware, started from the
stock bootloader, ran Matter and the Cloud, was updated over the LAN, and the units went back to
the stock firmware. Still unverified:

- How the stock bootloader treats `otadata` written by a newer ESP-IDF beyond starting the slot
  it selects, which it did on those units. The image does not rely on the bootloader to
  drop an image that fails: the application does it ([BOOT_HEALTH.md](BOOT_HEALTH.md), which
  lists what an application cannot cover). `tools/verify-firmware.py` requires that check in
  every image.
- What the range 0x3F3000 to 0x3F7FFF holds on a stock unit, and that
  `esp_partition_register_external()` and NVS behave on a unit as their sources read.
- The partition-table details that the dump did not settle: the subtype of `test`, flags.
- A return to the stock firmware on a unit beyond what the returns of 2026-12-11 showed (they
  worked); the emulated one above stops at the radio.
- The footprint of the Wi-Fi library in NVS, the real sizes of certificates and records written
  by actual controllers, and the number of sessions and subscriptions they keep: every figure
  marked assumed.
- The gate in front of Matter's storage: the rule, the classes and the power-loss behaviour were
  tested on the host over the NVS sources; that the linker's redirection, the mutex and the
  statistics behave the same on a unit, and that controllers react to `TableFull`,
  `RESOURCE_EXHAUSTED` and `Busy` as the specification describes, is untested. The paths of the
  SDK behind each class were read, not provoked. The assumptions are listed under "No state of
  the Matter store needs a serial cable".
- NVS under power loss on the system and device-record partitions, which have no gate and were
  not swept; the defect of blob replacement under "Not proven" applies to them as well.
- Flash wear: `coredump` takes every Matter write (counters, session and subscription
  records), spread over its 16 pages; it was not estimated.
- The MCU image store: that `mimcu` holds what the dump showed (erased flash), that the stock
  firmware ignores this store's content there if the unit returns to it, and the time of the
  one-time erase. The power-cut behaviour was tested on a model of NOR flash, not on the part.
- The first write to the registered range, which also makes its first NVS
  page, is the factory record the unit draws at its first start
  ([FACTORY_DATA.md](FACTORY_DATA.md)): the namespace `chip-factory` and 33 entries. That the
  stack's factory-data provider reads those keys as written is taken from its source.
