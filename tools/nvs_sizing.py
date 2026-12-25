#!/usr/bin/env python3
"""How many NVS entries the firmware's storage needs, for one to eight Matter fabrics.

Three questions (docs/STORAGE_MAP.md): does Matter's storage for eight fabrics fit the 16 pages
of the stock layout's `coredump` partition, does the stock `nvs` partition (4 pages) hold the
system storage assigned to it, and does the range registered below `minvs` (5 pages) hold the
device records: the Wi-Fi broker journal, the factory record and the Xiaomi enrollment.

Every figure carries its evidence class:
  source    read from the pinned SDK sources (sdk-versions.json): a buffer size, a key list,
            a format constant. For a variable-length record it is the largest size the code
            can store, which is usually above what a controller really sends.
  computed  derived from source figures by the rules in this file.
  assumed   not derivable from source: what controllers typically do, or the behaviour of a
            binary library. To be replaced by measurements on hardware.

The NVS accounting follows ESP-IDF's nvs_page.cpp, nvs_storage.cpp and nvs_pagemanager.cpp;
tools/nvs-host-check.sh replays synthetic records through that implementation on the host
and compares the entry counts and the page demand with this model.
"""
import argparse
from collections import namedtuple
import json
import subprocess

# ---- NVS format (source: nvs_flash/private_include/nvs_constants.h, src/nvs_page.hpp) ----
PAGE_BYTES = 4096
ENTRY_BYTES = 32
ENTRIES_PER_PAGE = 126                               # 4096 = 32 header + 32 bitmap + 126 * 32
CHUNK_MAX_BYTES = ENTRY_BYTES * (ENTRIES_PER_PAGE - 1)  # largest piece of a blob on one page
RESERVED_PAGES = 1                                   # PageManager keeps one page free to collect into
# Storage::writeMultiPageBlob() does not start a blob that needs more than the rest of the page
# when that rest is below a tenth of a page's data: it closes the page instead.
SMALL_TAILROOM_BYTES = CHUNK_MAX_BYTES // 10
# So a closed page can strand at most this many unwritten entries (12 data entries and the
# chunk header in front of them).
STRANDED_ENTRIES_PER_PAGE = (SMALL_TAILROOM_BYTES - 1) // ENTRY_BYTES + 1

SOURCE, COMPUTED, ASSUMED = 'source', 'computed', 'assumed'

MAX_FABRICS = 8


def blocks(size):
    return -(-size // ENTRY_BYTES)


def entries(kind, size=0):
    """Entries one value occupies when it is stored on one page."""
    if kind == 'int':                   # u8 ... u64: the value lives in the entry itself
        return 1
    if kind == 'str':                   # header entry + text with its terminator
        return 1 + blocks(size + 1)
    if kind == 'blob':                  # index entry + chunk header entry + data
        return 2 + blocks(size)
    raise ValueError(f'Unknown NVS value kind {kind!r}')


def struct_bytes(*fields):
    """connectedhomeip's TLV::EstimateStructOverhead(): 4 bytes per field, 2 for the structure."""
    return sum(fields) + 4 * len(fields) + 2


def usable_entries(pages):
    return (pages - RESERVED_PAGES) * ENTRIES_PER_PAGE


def capacity_with_headroom(pages, largest_record):
    """Live entries a partition can carry and still rewrite its largest record.

    A value is rewritten by storing the new copy before the old one is released, so the largest
    record must fit beside everything else; and every page but the reserved one may have stranded
    its tail. Garbage collection then always finds a page to reclaim.
    """
    return (pages - RESERVED_PAGES) * (ENTRIES_PER_PAGE - STRANDED_ENTRIES_PER_PAGE) - largest_record


def pages_needed(live_entries, largest_record):
    pages = RESERVED_PAGES + 1
    while capacity_with_headroom(pages, largest_record) < live_entries:
        pages += 1
    return pages


class Pages:
    """Where ESP-IDF puts values written one after another into an empty partition.

    Follows Storage::writeItem() and Storage::writeMultiPageBlob() without garbage collection:
    enough for the page demand of a first fill, which tools/nvs-host-check.sh compares with the
    real implementation.
    """

    def __init__(self):
        self.pages = 1
        self.next = 0        # next free entry of the current page
        self.used = 0        # entries written

    def _new_page(self):
        self.pages += 1
        self.next = 0

    def _tailroom(self):
        return (ENTRIES_PER_PAGE - self.next - 1) * ENTRY_BYTES if self.next < ENTRIES_PER_PAGE - 1 else 0

    def _fixed(self, count):
        if self.next + count > ENTRIES_PER_PAGE:
            self._new_page()
        self.next += count
        self.used += count

    def write(self, kind, size=0):
        if kind != 'blob':
            self._fixed(entries(kind, size))
            return
        remaining, first = size, True
        while True:
            tailroom = self._tailroom()
            if first and (tailroom < size or (tailroom == 0 and size == 0)) and tailroom < SMALL_TAILROOM_BYTES:
                self._new_page()
                continue
            chunk = min(remaining, tailroom)
            remaining -= chunk
            first = False
            self.next += 1 + blocks(chunk)
            self.used += 1 + blocks(chunk)
            if remaining or tailroom - chunk < ENTRY_BYTES:
                self._new_page()
            if not remaining:
                self._fixed(1)      # the blob index
                return


# ---- Build-time limits (source: sdkconfig of the build, CHIPConfig.h, CHIPPlatformConfig.h) ----
SESSIONS_PER_FABRIC = 3            # CHIP_CONFIG_CASE_SESSION_RESUME_CACHE_SIZE = 3 * fabrics
SUBSCRIPTIONS_PER_FABRIC = 3       # CHIP_IM_MAX_NUM_SUBSCRIPTIONS = 3 * fabrics
PATHS_PER_FABRIC = 9               # CHIP_IM_SERVER_MAX_NUM_PATH_GROUPS_FOR_SUBSCRIPTIONS = 3 * subscriptions,
#                                    once for attribute paths and once for event paths
ACL_ENTRIES_PER_FABRIC = 4         # CHIP_CONFIG_EXAMPLE_ACCESS_CONTROL_MAX_ENTRIES_PER_FABRIC
ACL_SUBJECTS, ACL_TARGETS = 4, 3   # ..._MAX_SUBJECTS_PER_ENTRY, ..._MAX_TARGETS_PER_ENTRY
# esp-matter creates its own group data provider (esp_matter_core.cpp) for
# (CONFIG_ESP_MATTER_MAX_DYNAMIC_ENDPOINT_COUNT - 1) * CONFIG_MAX_GROUPS_PER_FABRIC_PER_ENDPOINT groups per
# fabric, not for connectedhomeip's CHIP_CONFIG_MAX_GROUPS_PER_FABRIC (4); the provider allows as many
# key-map entries as groups.
GROUPS_PER_FABRIC = (6 - 1) * 4
# The image built with the MIIO extensions (docs/AUTO_CURVE.md, "Matter endpoints"): 13 endpoints with the same
# 4 groups per fabric each (CHIP requires at least 4 per group endpoint), so (13 - 1) * 4, more than
# above, though Groups is only on EP1, EP8 and EP9. A group
# can name three endpoints. Scenes Management is on EP8 and EP9 only: per endpoint at most
# CHIP_CONFIG_MAX_SCENES_TABLE_SIZE (16) scenes, (16 - 1) / 2 of them per fabric.
EXT_GROUPS_PER_FABRIC = (13 - 1) * 4
EXT_GROUP_ENDPOINTS = 3
SCENE_ENDPOINTS = 2
SCENES_PER_ENDPOINT = 16
SCENES_PER_FABRIC = (SCENES_PER_ENDPOINT - 1) // 2
GROUP_KEYS_PER_FABRIC = 3          # CONFIG_MAX_GROUP_KEYS_PER_FABRIC
BINDINGS_PER_FABRIC = 4            # CHIP_CONFIG_MAX_BINDING_ENTRIES_PER_FABRIC

# ---- Record sizes (source: the named constants and buffers of connectedhomeip) ----
CERT_MAX = 400                                         # kMaxCHIPCertLength
FABRIC_METADATA_MAX = struct_bytes(2, 32)              # FabricInfo::MetadataTLVMaxSize()
OPERATIONAL_KEY_MAX = struct_bytes(2, 97)              # OpKeyTLVMaxSize(), P256SerializedKeypair
ACL_ENTRY_MAX = 17 + 8 + 9 * ACL_SUBJECTS + 14 * ACL_TARGETS  # kEncodedEntryTotalBytes
ACL_EXTENSION_MAX = 128                                # kExtensionDataMaxLength
GROUP_RECORD_MAX = 128                                 # GroupDataProviderImpl kPersistentBufferMax
# The group store's records are far below its buffer. Their fields, walked in GroupDataProviderImpl.cpp
# (computed): a group with a 16-character name 36 bytes, an endpoint of a group 10, a key-map entry 14,
# the group data of a fabric 30. The entry counts below hold for anything up to 64, 32, 32 and 32 bytes.
GROUP_INFO_MAX, GROUP_ENDPOINT_MAX, GROUP_KEY_MAP_MAX, FABRIC_GROUPS_MAX = 36, 10, 14, 30
SCOPED_NODE_MAX = struct_bytes(8, 1)                   # MaxScopedNodeIdSize()
SESSION_STATE_MAX = struct_bytes(16, 32, 12)           # SimpleSessionResumptionStorage::MaxStateSize()
PATH_MAX = struct_bytes(1, 2, 4, 4)                    # one path of a stored subscription
BINDING_ENTRY_MAX = struct_bytes(1, 2, 4, 2, 8, 1)     # binding::Table::kEntryStorageSize
BINDING_LIST_MAX = struct_bytes(4, 1)                  # kListInfoStorageSize
SCENE_ENTRY_MAX = 256                                  # CHIP_CONFIG_SCENES_MAX_SERIALIZED_SCENE_SIZE_BYTES
FABRIC_SCENES_MAX = 128                                # Serializer::kFabricMaxBytes() of the scene table
OTA_PROVIDER_MAX = 19                                  # kProviderMaxSerializedSize
COMMIT_MARKER_MAX = struct_bytes(1, 1, 8, 8)           # CommitMarkerContextTLVMaxSize()
LAST_KNOWN_GOOD_TIME_MAX = struct_bytes(4, 4)          # LastKnownGoodTimeTLVMaxSize()
TRUSTED_TIME_SOURCE_MAX = struct_bytes(1, 8, 2)
DEFAULT_NTP_MAX = 128                                  # kMaxDefaultNTPSize
TIME_ZONE_LIST_MAX = struct_bytes(4, 8, 64) * 2 + 2    # CHIP_CONFIG_TIME_ZONE_LIST_MAX_SIZE = 2
DST_OFFSET_LIST_MAX = struct_bytes(4, 8, 8) * 2 + 2    # CHIP_CONFIG_DST_OFFSET_LIST_MAX_SIZE = 2
PHY_CALIBRATION_BYTES = 4 + 6 + 1894                   # esp_phy_calibration_data_t
WIFI_JOURNAL_BYTES = 512                               # wifi_broker::kBlobSize
WIFI_JOURNAL_REQUIRED_AVAILABLE = (WIFI_JOURNAL_BYTES + 31) // 32 + 4 + 126  # NvsStorage::kRequiredAvailableEntries


def subscription_max(attribute_paths, event_paths):
    """SimpleSubscriptionResumptionStorage::MaxSubscriptionSize() for a given number of paths."""
    paths = struct_bytes(PATH_MAX * attribute_paths) + struct_bytes(PATH_MAX * event_paths)
    return struct_bytes(SCOPED_NODE_MAX, 4, 2, 2, 1, paths)


def session_index_max(fabrics):
    return struct_bytes((1 + SCOPED_NODE_MAX) * SESSIONS_PER_FABRIC * fabrics)  # MaxIndexSize()


def fabric_index_max(fabrics):
    return struct_bytes(1, fabrics * 2 + 1)            # IndexInfoTLVMaxSize()


# A record: `count` values of `kind`, each `size` bytes, with the evidence class of the size and
# of the count. `count` and `size` may depend on the number of fabrics.
Record = namedtuple('Record', ('name', 'kind', 'size', 'count', 'size_class', 'count_class', 'note'))


def _r(name, kind, size, count, size_class, count_class, note):
    return Record(name, kind, size, count, size_class, count_class, note)


def matter_records(fabrics, worst, ext=False):
    """What connectedhomeip and esp-matter keep in the Matter partition for `fabrics` fabrics.

    ext=True: the image built with the MIIO extensions, with its groups and scenes (above).

    worst=True: every record at the largest size its code can store and every table full.
    worst=False: one typical commissioned fabric each: three certificates of the size the large
    ecosystems issue, two access-control entries, the identity-protection key set, two resumable
    sessions and two persisted subscriptions with a wildcard path each.
    """
    n = fabrics
    groups = EXT_GROUPS_PER_FABRIC if ext else GROUPS_PER_FABRIC
    if worst:
        per_fabric = [
            _r('f/<i>/n,i,r certificates', 'blob', CERT_MAX, 3 * n, SOURCE, SOURCE, 'kMaxCHIPCertLength'),
            _r('f/<i>/m fabric metadata', 'blob', FABRIC_METADATA_MAX, n, SOURCE, SOURCE, 'MetadataTLVMaxSize()'),
            _r('f/<i>/o operational key', 'blob', OPERATIONAL_KEY_MAX, n, SOURCE, SOURCE, 'OpKeyTLVMaxSize()'),
            _r('f/<i>/ac/0/<e> access control', 'blob', ACL_ENTRY_MAX, ACL_ENTRIES_PER_FABRIC * n, SOURCE, SOURCE,
               'kEncodedEntryTotalBytes, 4 entries per fabric'),
            _r('f/<i>/g group fabric data', 'blob', FABRIC_GROUPS_MAX, n, COMPUTED, SOURCE, 'FabricData, seven integers'),
            _r('f/<i>/k/<s> group key sets', 'blob', GROUP_RECORD_MAX, GROUP_KEYS_PER_FABRIC * n, SOURCE, SOURCE,
               'kPersistentBufferMax (120 bytes walked), 3 per fabric'),
            _r('f/<i>/gk/<m> group key map', 'blob', GROUP_KEY_MAP_MAX, groups * n, COMPUTED, SOURCE,
               'KeyMapData, one per group'),
            _r('f/<i>/g/<g> groups', 'blob', GROUP_INFO_MAX, groups * n, COMPUTED, SOURCE,
               f'GroupData with a 16-character name, {groups} per fabric'),
            _r('f/<i>/g/<g>/e/<e> group endpoints', 'blob', GROUP_ENDPOINT_MAX,
               groups * (EXT_GROUP_ENDPOINTS if ext else 1) * n, COMPUTED, SOURCE,
               'EndpointData; the Groups cluster is on EP1, EP8 and EP9' if ext
               else 'EndpointData; the Groups cluster is on one endpoint'),
            _r('f/<i>/s/<node> session state', 'blob', SESSION_STATE_MAX, SESSIONS_PER_FABRIC * n, SOURCE, SOURCE,
               'MaxStateSize(), cache of 3 per fabric'),
            _r('g/s/<id> session link', 'blob', SCOPED_NODE_MAX, SESSIONS_PER_FABRIC * n, SOURCE, SOURCE,
               'MaxScopedNodeIdSize()'),
            _r('g/su/<k> subscriptions', 'blob', subscription_max(PATHS_PER_FABRIC // SUBSCRIPTIONS_PER_FABRIC,
                                                                 PATHS_PER_FABRIC // SUBSCRIPTIONS_PER_FABRIC),
               SUBSCRIPTIONS_PER_FABRIC * n, COMPUTED, SOURCE,
               'MaxSubscriptionSize() with the path pools shared evenly: 3 attribute and 3 event paths each'),
            _r('g/bt/<k> bindings', 'blob', BINDING_ENTRY_MAX, BINDINGS_PER_FABRIC * n, SOURCE, SOURCE,
               'kEntryStorageSize, 4 per fabric'),
        ]
        if ext:
            per_fabric += [
                _r('f/<i>/e/<e>/sc fabric scene data', 'blob', FABRIC_SCENES_MAX, SCENE_ENDPOINTS * n, SOURCE, SOURCE,
                   'kFabricMaxBytes(), EP8 and EP9'),
                _r('f/<i>/e/<e>/sc/<k> scenes', 'blob', SCENE_ENTRY_MAX,
                   SCENE_ENDPOINTS * min(SCENES_PER_ENDPOINT, SCENES_PER_FABRIC * n), SOURCE, SOURCE,
                   'kEntryMaxBytes(); 16 per endpoint, 7 of them per fabric'),
                _r('g/scc/e/<e> scene counts', 'blob', 8, SCENE_ENDPOINTS, ASSUMED, SOURCE, 'one per endpoint'),
            ]
    else:
        per_fabric = [
            _r('f/<i>/n,i,r certificates', 'blob', 260, 3 * n, ASSUMED, ASSUMED,
               'operational, intermediate and root certificate in Matter TLV form'),
            _r('f/<i>/m fabric metadata', 'blob', 16, n, ASSUMED, SOURCE, 'vendor id and a short label'),
            _r('f/<i>/o operational key', 'blob', OPERATIONAL_KEY_MAX, n, SOURCE, SOURCE, 'OpKeyTLVMaxSize()'),
            _r('f/<i>/ac/0/<e> access control', 'blob', 40, 2 * n, ASSUMED, ASSUMED, 'two entries with one subject'),
            _r('f/<i>/g group fabric data', 'blob', 32, n, ASSUMED, SOURCE, 'written with the first key set'),
            _r('f/<i>/k/0 identity-protection key set', 'blob', 96, n, ASSUMED, SOURCE, 'one epoch key'),
            _r('f/<i>/s/<node> session state', 'blob', SESSION_STATE_MAX, 2 * n, SOURCE, ASSUMED, 'two controllers'),
            _r('g/s/<id> session link', 'blob', SCOPED_NODE_MAX, 2 * n, SOURCE, ASSUMED, 'two controllers'),
            _r('g/su/<k> subscriptions', 'blob', subscription_max(1, 1), 2 * n, COMPUTED, ASSUMED,
               'two controllers, one attribute and one event path each'),
        ]
    shared = [
        _r('namespaces', 'int', 0, 5, SOURCE, SOURCE, 'chip-config, chip-counters, CHIP_KVS, esp_matter_kvs, node'),
        _r('chip-config integers', 'int', 0, 2, SOURCE, ASSUMED, 'fail-safe-armed, reg-location'),
        _r('chip-config strings', 'str', 32 if worst else 2, 2, SOURCE if worst else ASSUMED, ASSUMED,
           'country-code, unique-id'),
        _r('chip-counters', 'int', 0, 5 if worst else 3, SOURCE, SOURCE if not worst else ASSUMED,
           'reboot-count, up-time, total-hours; two more allowed for'),
        _r('esp-matter attributes', 'int', 0, 7, SOURCE, COMPUTED,
           'OnOff, StartUpOnOff, FanMode, CurrentMode, StartUpMode, OnMode and the endpoint counter'),
        _r('g/fidx fabric index', 'blob', fabric_index_max(MAX_FABRICS), 1, SOURCE, SOURCE, 'IndexInfoTLVMaxSize()'),
        _r('g/lkgt last known good time', 'blob', LAST_KNOWN_GOOD_TIME_MAX, 1, SOURCE, SOURCE, ''),
        _r('g/gdc, g/gcc group counters', 'blob', 4, 2, SOURCE, SOURCE, 'PersistedCounter<uint32_t>'),
        _r('g/im/ec event counter', 'blob', 8, 1, SOURCE, SOURCE, 'PersistedCounter<EventNumber>'),
        _r('g/sri session index', 'blob', session_index_max(n) if worst else struct_bytes(20 * 2 * n), 1,
           SOURCE if worst else COMPUTED, SOURCE, 'MaxIndexSize()'),
        _r('g/sum subscription count', 'blob', 2, 1, SOURCE, SOURCE, 'uint16_t'),
        _r('code-driven cluster attributes', 'blob', 32 if worst else 8, 16 if worst else 6, ASSUMED, ASSUMED,
           'g/a/... and g/sa/...: node label, location, filter change time and the like'),
    ]
    if worst:
        shared += [
            _r('g/fs/c fabric commit marker', 'blob', COMMIT_MARKER_MAX, 1, SOURCE, SOURCE, 'present during a commit'),
            _r('g/gfl group fabric list', 'blob', 32, 1, SOURCE, SOURCE, 'FabricList, a 32-byte buffer'),
            _r('g/bt binding list', 'blob', BINDING_LIST_MAX, 1, SOURCE, SOURCE, 'kListInfoStorageSize'),
            _r('g/o/dp update providers', 'blob', OTA_PROVIDER_MAX * n + 2, 1, SOURCE, SOURCE,
               'kProviderListMaxSerializedSize'),
            _r('g/o/cp, ut, us, tv update state', 'blob', 32, 4, SOURCE, SOURCE, 'provider, token, state, version'),
            _r('g/ts/tz time zones', 'blob', TIME_ZONE_LIST_MAX, 1, SOURCE, SOURCE, 'two entries'),
            _r('g/ts/dsto DST offsets', 'blob', DST_OFFSET_LIST_MAX, 1, SOURCE, SOURCE, 'two entries'),
            _r('wifi-ssid, wifi-pass legacy keys', 'blob', 64, 2, SOURCE, SOURCE,
               'kept while an update awaits confirmation'),
        ]
    else:
        shared += [
            _r('g/ts/tz, dsto time zone', 'blob', 40, 2, ASSUMED, ASSUMED, 'one zone, one DST period'),
        ]
    return per_fabric + shared


BOOT_HEALTH_BYTES = 28                                 # boot_health_record_t (main/boot_health_core.h)
FACTORY_SEAL_BYTES = 164                               # the seal of main/factory_record.c
AUTOCURVE_TEXT_BYTES = 88                              # base64 of 65 bytes (main/autocurve_state.c)


def system_records():
    """What `nvs` holds: the ESP-IDF system data, the application's own small namespaces and the
    boot health record."""
    return [
        _r('namespaces', 'int', 0, 5, SOURCE, SOURCE, 'nvs.net80211, phy, ota_identity, uart_guard, purifier'),
        _r('phy: cal_data', 'blob', PHY_CALIBRATION_BYTES, 1, SOURCE, SOURCE, 'esp_phy_calibration_data_t'),
        _r('phy: cal_mac', 'blob', 6, 1, SOURCE, SOURCE, ''),
        _r('phy: cal_version', 'int', 0, 1, SOURCE, SOURCE, ''),
        _r('nvs.net80211: Wi-Fi library', 'int', 0, 100, ASSUMED, ASSUMED,
           'closed library; about 50 keys, among them a 700-byte access point list'),
        _r('ota_identity: candidate', 'blob', 72, 1, COMPUTED, SOURCE, 'two versions and two 32-byte names'),
        _r('uart_guard: ambiguous', 'int', 0, 1, SOURCE, SOURCE, ''),
        _r('purifier: model', 'blob', 64, 1, ASSUMED, SOURCE, 'fan model parameters'),
        _r('purifier: air_policy, rule0..7', 'int', 0, 9, SOURCE, ASSUMED, ''),
        _r('purifier: kind, particles, mcu_auto', 'int', 0, 3, SOURCE, SOURCE,
           'model of the unified image, PM1 and PM10, controller firmware'),
        _r('namespace', 'int', 0, 1, SOURCE, SOURCE, 'boot_health'),
        _r('boot_health: state', 'blob', BOOT_HEALTH_BYTES, 1, SOURCE, SOURCE, 'trial and confirmation record'),
        _r('boot_health: stock', 'blob', 8, 1, SOURCE, SOURCE, 'identifier of the stock image, recorded once'),
        # images with the MIIO extensions only (docs/AUTO_CURVE.md); counted for every image, the larger case.
        _r('namespace', 'int', 0, 1, SOURCE, SOURCE, 'autocurve'),
        _r('autocurve: state_a, state_b', 'str', AUTOCURVE_TEXT_BYTES, 2, SOURCE, SOURCE,
           'the curve profiles, contexts and context rules, two records written in turn'),
        _r('autocurve: su_skip', 'str', 32, 1, SOURCE, SOURCE,
           'the version an OTA boots, at most 31 characters; erased at that boot'),
    ]


def journal_records():
    return [
        _r('namespace', 'int', 0, 1, SOURCE, SOURCE, 'wifi_broker'),
        _r('wifi_broker: state', 'blob', WIFI_JOURNAL_BYTES, 1, SOURCE, SOURCE, 'the journal'),
    ]


def device_records(model_id="zhimi.airpurifier.mb3"):
    """What the range registered below `minvs` holds: the Wi-Fi broker journal, the Xiaomi
    enrollment record and the factory record a unit draws itself (main/factory_record.c)."""
    product, board = {
        "zhimi.airpurifier.mb3": ("Mi Air Purifier 3H", "MB3 prototype"),
        "mijia.vacuum.v2": ("Mi Robot Vacuum-Mop Essential", "MJSTG1"),
    }[model_id]
    return journal_records() + [
        _r('namespaces', 'int', 0, 2, SOURCE, SOURCE, 'chip-factory, xiaomi'),
        _r('xiaomi: did, account_uid, cloud_enabled, region', 'int', 0, 4, SOURCE, SOURCE, ''),
        _r('xiaomi: mac', 'blob', 6, 1, SOURCE, SOURCE, ''),
        _r('xiaomi: lan_token', 'blob', 16, 1, SOURCE, SOURCE, ''),
        # Every key main/factory_record.c writes, at its size (tests/nvs_sizing_test.py compares
        # this list with that source and with the instance texts of the image).
        _r('chip-factory: discriminator, iteration-count', 'int', 0, 2, SOURCE, SOURCE, ''),
        _r('chip-factory: salt', 'str', 44, 1, SOURCE, SOURCE, '32 bytes as base64'),
        _r('chip-factory: verifier', 'str', 132, 1, SOURCE, SOURCE, '97 bytes as base64'),
        _r('chip-factory: 3h-record', 'blob', FACTORY_SEAL_BYTES, 1, SOURCE, SOURCE, 'the seal: the record itself'),
        _r('chip-factory: rd-id-uid', 'blob', 16, 1, SOURCE, SOURCE, 'unique id for the rotating device id'),
        _r('chip-factory: serial-num', 'str', 12, 1, SOURCE, SOURCE, 'station MAC address, 12 hexadecimal digits'),
        _r('chip-factory: vendor-name', 'str', 31, 1, SOURCE, SOURCE, 'Xiaomi Communications Co., Ltd.'),
        _r('chip-factory: product-name', 'str', len(product), 1, SOURCE, SOURCE, product),
        _r('chip-factory: hw-ver-str', 'str', len(board), 1, SOURCE, SOURCE, board),
        _r('chip-factory: vendor-id, product-id, hardware-ver', 'int', 0, 3, SOURCE, SOURCE, ''),
        # Present only while the owner's request for a new record is carried out
        # (docs/FACTORY_DATA.md, "Replacing the record"): counted, so that the peak fits.
        _r('chip-factory: 3h-next', 'blob', FACTORY_SEAL_BYTES, 1, SOURCE, SOURCE, 'the new seal, until it is the record'),
        _r('chip-factory: 3h-renew', 'int', 0, 1, SOURCE, SOURCE, 'the request: the CRC of the seal to replace'),
    ]


def total(records):
    """(live entries, entries of the largest single value, share of the entries per evidence class)."""
    live, largest = 0, 0
    classes = {SOURCE: 0, COMPUTED: 0, ASSUMED: 0}
    for record in records:
        each = entries(record.kind, record.size)
        live += each * record.count
        largest = max(largest, each)
        weakest = ASSUMED if ASSUMED in (record.size_class, record.count_class) else (
            COMPUTED if COMPUTED in (record.size_class, record.count_class) else SOURCE)
        classes[weakest] += each * record.count
    return live, largest, classes


def largest_subscription_entries(fabrics):
    """Entries of one stored subscription that holds every path of both pools (source:
    MaxSubscriptionSize() with CHIP_IM_SERVER_MAX_NUM_PATH_GROUPS_FOR_SUBSCRIPTIONS paths), with
    a chunk header for the second page such a record can reach. The record sets spread the
    pools evenly, which costs more entries in total; this is the largest single record and
    decides how much room a rewrite needs."""
    return entries('blob', subscription_max(PATHS_PER_FABRIC * fabrics, PATHS_PER_FABRIC * fabrics)) + 1


def matter_summary(pages=16, ext=False):
    rows = []
    for fabrics in range(1, MAX_FABRICS + 1):
        row = {'fabrics': fabrics}
        for name, worst in (('typical', False), ('worst', True)):
            live, largest, classes = total(matter_records(fabrics, worst, ext))
            if worst:
                largest = max(largest, largest_subscription_entries(fabrics))
            row[name] = {'entries': live, 'largest_record': largest, 'pages_needed': pages_needed(live, largest),
                         'capacity': capacity_with_headroom(pages, largest), 'by_class': classes}
        rows.append(row)
    return rows


def journal_limit(pages):
    """Used entries above which the Wi-Fi broker refuses to write its journal: nvs_get_stats()
    gives available = total - used - one page, and the journal needs its floor of them."""
    return pages * ENTRIES_PER_PAGE - ENTRIES_PER_PAGE - WIFI_JOURNAL_REQUIRED_AVAILABLE


def _summary(records, pages):
    live, largest, classes = total(records)
    capacity = capacity_with_headroom(pages, largest)
    return {'entries': live, 'largest_record': largest, 'by_class': classes, 'usable': usable_entries(pages),
            'capacity': capacity, 'margin': capacity - live}


def system_summary(pages=4):
    """`nvs`: system storage only."""
    return _summary(system_records(), pages)


def device_summary(pages=5):
    """The device records. The journal lives here, so its floor of free entries applies here."""
    row = _summary(device_records(), pages)
    row['journal_limit'] = journal_limit(pages)
    row['journal_margin'] = row['journal_limit'] - row['entries']
    return row


# ---- The reserve that keeps Matter's storage from running out (main/matter_store_rule.h) ----
# docs/STORAGE_MAP.md, "Admission and recovery". Every figure is derived here;
# tests/nvs_sizing_test.py keeps the header equal to it, main/matter_lifecycle.cpp stops the build
# when a limit of the SDK they rest on changes, and tools/nvs-host-check/nvs_store_gate.cpp runs
# the firmware's rule over the NVS implementation.
UNSPLIT_BLOB_BYTES = SMALL_TAILROOM_BYTES      # a blob up to this size is written whole or not started


def cost(kind, size, pages):
    """The most a write takes: a blob that may be split pays a chunk header per further page."""
    each = entries(kind, size)
    if kind == 'blob' and size > UNSPLIT_BLOB_BYTES:
        each += min(blocks(size) - 1, pages - RESERVED_PAGES - 1)
    return each


def placement(kind, size, pages):
    """Available entries with which NVS is certain to place a value, however the unused entries
    are spread over the pages. Garbage collection hands out the page with the most unused
    entries: with more than (span - 1) per page available one page has a whole span, and the
    index entry of a blob can go to another page. A blob that may be split needs one page it
    can start in (more than 13 unused) and room for its data with a header per page."""
    data_pages = pages - RESERVED_PAGES
    if kind == 'blob' and size > UNSPLIT_BLOB_BYTES:
        return cost(kind, size, pages) + STRANDED_ENTRIES_PER_PAGE * data_pages
    span = entries(kind, size) - (1 if kind == 'blob' else 0)
    return max((span - 1) * data_pages + 1, entries(kind, size))


# Largest record the stack replaces on its own behalf: the session index at its buffer bound,
# which may be split over every page (486 bytes: 18 entries and 14 further chunk headers).
GATE_REWRITE_ENTRIES = cost('blob', session_index_max(MAX_FABRICS), 16)
# Must-succeed records that can still appear on a store the stack has started on once (the
# records of the first start are then there and are only ever replaced in place): the fabric
# index and the commit marker, the subscription count, which is deleted with the last stored
# subscription and written again at the next start, the seven attributes esp-matter stores
# without reporting a failure, and the regulatory location with the country code.
GATE_INTERNAL_RECORDS = [
    ('g/fidx', 'blob', fabric_index_max(MAX_FABRICS), 1), ('g/fs/c', 'blob', COMMIT_MARKER_MAX, 1),
    ('g/sum', 'blob', 2, 1), ('esp_matter_kvs attributes', 'int', 0, 7),
    ('chip-config reg-location', 'int', 0, 1), ('chip-config country-code', 'str', 2, 1),
]
GATE_INTERNAL_ENTRIES = sum(entries(kind, size) * count for _, kind, size, count in GATE_INTERNAL_RECORDS)
# Records of the first start, for the document: namespaces, counters, the unique id and the time.
GATE_FIRST_START_ENTRIES = 5 + 2 + entries('str', 16) + entries('blob', LAST_KNOWN_GOOD_TIME_MAX) + 2 * entries('blob', 4) \
    + entries('blob', 8)
# Later records of an operation whose first record was admitted, at their largest growth: the
# session link and the index when it first passes the size from which it may be split; the group
# data of a fabric and the fabric list after a key set; a group after its endpoint. Two steps.
GATE_CHAIN_STEP = 8
GATE_CHAINS = {
    'session': entries('blob', SCOPED_NODE_MAX) + cost('blob', UNSPLIT_BLOB_BYTES + 20, 16) - entries('blob', UNSPLIT_BLOB_BYTES),
    'key set': entries('blob', 32) + entries('blob', GROUP_RECORD_MAX),
    'group': entries('blob', 64),
}
GATE_CHAIN_ENTRIES = -(-max(GATE_CHAINS.values()) // GATE_CHAIN_STEP) * GATE_CHAIN_STEP
# One commit: three certificates, the metadata and the operational key.
GATE_COMMIT_ENTRIES = 3 * entries('blob', CERT_MAX) + entries('blob', FABRIC_METADATA_MAX) + entries('blob', OPERATIONAL_KEY_MAX)
# The access-control entries of one fabric: their store cannot report a failure.
GATE_ACL_ENTRIES = ACL_ENTRIES_PER_FABRIC * entries('blob', ACL_ENTRY_MAX)
# Everything AddNOC and its commit write, the access-control entry aside: the commit, and the
# identity-protection key set with the fabric's group data and the fabric list at the buffer bound.
GATE_ADD_ENTRIES = GATE_COMMIT_ENTRIES + 3 * entries('blob', GROUP_RECORD_MAX)
# Working records allowed for per fabric when one is admitted: what a typical fabric stores after
# it was commissioned (a second access-control entry, two sessions, two subscriptions).
GATE_GROWTH_ENTRIES = entries('blob', 40) + 2 * (entries('blob', SESSION_STATE_MAX) + entries('blob', SCOPED_NODE_MAX)) \
    + 2 * entries('blob', subscription_max(1, 1))


def gate_floor(pages):
    """Available entries with which every must-succeed write is certain to be placed."""
    return STRANDED_ENTRIES_PER_PAGE * (pages - RESERVED_PAGES) + GATE_REWRITE_ENTRIES


def gate_reserve(pages, fabrics):
    """What refusable writes must leave available."""
    return gate_floor(pages) + GATE_INTERNAL_ENTRIES + GATE_CHAIN_ENTRIES + GATE_COMMIT_ENTRIES \
        + GATE_ACL_ENTRIES * fabrics


def gate_admits(pages, existing, available):
    """Is one more fabric admitted beside `existing` ones? Its records, the reserve with it, and
    the allowance for working records for every fabric."""
    return existing < MAX_FABRICS and available >= GATE_ADD_ENTRIES + gate_reserve(pages, existing + 1) \
        + GATE_GROWTH_ENTRIES * (existing + 1)


# What Matter's storage holds before the first fabric: the records of the first start, the
# attributes esp-matter stores and the default time zone.
GATE_UNCOMMISSIONED_ENTRIES = GATE_FIRST_START_ENTRIES + 7 + entries('blob', 10)


def gate_admitted_fabrics(pages, worst, ext=False):
    """How many fabrics of the model's typical or worst-case size are admitted one after another,
    each having stored everything of its size before the next one asks."""
    admitted = 0
    while admitted < MAX_FABRICS:
        used = total(matter_records(admitted, worst, ext))[0] if admitted else GATE_UNCOMMISSIONED_ENTRIES
        if not gate_admits(pages, admitted, usable_entries(pages) - used):
            break
        admitted += 1
    return admitted


def gate_summary(pages=16):
    return {
        'rewrite': GATE_REWRITE_ENTRIES, 'internal': GATE_INTERNAL_ENTRIES, 'chain': GATE_CHAIN_ENTRIES,
        'commit': GATE_COMMIT_ENTRIES, 'acl_per_fabric': GATE_ACL_ENTRIES, 'add': GATE_ADD_ENTRIES,
        'growth_per_fabric': GATE_GROWTH_ENTRIES, 'first_start': GATE_FIRST_START_ENTRIES,
        'floor': gate_floor(pages), 'reserve': [gate_reserve(pages, n) for n in range(MAX_FABRICS + 1)],
        'admitted_typical': gate_admitted_fabrics(pages, False), 'admitted_worst': gate_admitted_fabrics(pages, True),
        'ext_admitted_typical': gate_admitted_fabrics(pages, False, True),
        'ext_admitted_worst': gate_admitted_fabrics(pages, True, True),
    }


def synthetic(records):
    """The values of a record set as (kind, size) pairs, for tools/nvs-host-check.sh."""
    return [(record.kind, record.size) for record in records for _ in range(record.count)]


def first_fill(values):
    """(entries, pages) the model expects after writing one namespace and the values in order."""
    pages = Pages()
    pages.write('int')
    for kind, size in values:
        pages.write(kind, size)
    return pages.used, pages.pages


def replay(binary, values, pages, rounds):
    """Run the values through the real NVS implementation (tools/nvs-host-check)."""
    lines = [f'pages {pages}', f'rounds {rounds}'] + [kind if kind == 'int' else f'{kind} {size}' for kind, size in values]
    result = subprocess.run([str(binary)], input='\n'.join(lines) + '\n', capture_output=True, text=True)
    if result.returncode:
        raise RuntimeError(f'nvs_host_check exited with {result.returncode}')
    return json.loads(result.stdout)


def host_check(binary, rounds=20):
    """Compare the model with the real implementation; returns (report lines, problems)."""
    report, problems = [], []
    sets = [(f'{fabrics} fabrics, {name}', matter_records(fabrics, worst))
            for fabrics in (1, 2, 4, 6, 8) for name, worst in (('typical', False), ('worst case', True))]
    sets += [('system storage', system_records()), ('device records', device_records())]
    for name, records in sets:
        values = synthetic(records)
        live, largest, _ = total(records)
        entries_expected, pages_expected = first_fill(values)
        needed = pages_needed(live, largest)
        filled = replay(binary, values, max(needed, pages_expected + RESERVED_PAGES), 0)
        if (filled['fill_failed_at'], filled['used_entries'], filled['pages_after_fill']) != (-1, entries_expected, pages_expected):
            problems.append(f'{name}: first fill is {filled["used_entries"]} entries on {filled["pages_after_fill"]} pages, '
                            f'model says {entries_expected} on {pages_expected}')
        if entries_expected < live + 1:
            problems.append(f'{name}: the closed form ({live}) is above the page-by-page count ({entries_expected - 1})')
        churned = replay(binary, values, needed, rounds)
        if churned['fill_failed_at'] != -1 or churned['churn_failed_at'] != -1 or churned['unreadable'] or \
                churned['rounds_completed'] != rounds:
            problems.append(f'{name}: rewriting every value {rounds} times fails on the {needed} pages the model asks for')
        smallest = needed
        while smallest > RESERVED_PAGES + 1:
            trial = replay(binary, values, smallest - 1, rounds)
            if trial['fill_failed_at'] != -1 or trial['churn_failed_at'] != -1 or trial['unreadable']:
                break
            smallest -= 1
        report.append(f'{name}: {live} entries (first fill {entries_expected - 1} on {pages_expected} pages); model asks for '
                      f'{needed} pages; the implementation survives {rounds} rewrites of every value on {smallest}')
    return report, problems


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--json', action='store_true', help='print the summaries as JSON')
    parser.add_argument('--records', choices=('typical', 'worst', 'system', 'device'),
                        help='list one record set (8 fabrics; the factory record a unit draws itself)')
    parser.add_argument('--ext', action='store_true',
                        help='the Matter records of the image built with the MIIO extensions (groups on three endpoints, scenes)')
    parser.add_argument('--host-check', metavar='BINARY',
                        help='compare the model with the NVS implementation built by tools/nvs-host-check.sh')
    args = parser.parse_args()
    if args.host_check:
        report, problems = host_check(args.host_check)
        print('\n'.join(report))
        if problems:
            raise SystemExit('NVS model and implementation disagree:\n' + '\n'.join(problems))
        print('nvs host check: the model matches the implementation on every record set')
        return
    if args.records:
        records = (system_records() if args.records == 'system'
                   else device_records() if args.records == 'device'
                   else matter_records(MAX_FABRICS, args.records == 'worst', args.ext))
        print(f'{"record":44} {"kind":4} {"bytes":>5} {"count":>5} {"entries":>7}  size/count evidence')
        for record in records:
            print(f'{record.name:44} {record.kind:4} {record.size:5} {record.count:5} '
                  f'{entries(record.kind, record.size) * record.count:7}  {record.size_class}/{record.count_class}')
        print(f'{"total":44} {"":4} {"":5} {"":5} {total(records)[0]:7}')
        return
    matter, system, device = matter_summary(ext=args.ext), system_summary(), device_summary()
    if args.json:
        print(json.dumps({'matter': matter, 'system': system, 'device': device, 'gate': gate_summary()}, indent=2))
        return
    if args.ext:
        print('Matter storage of the image built with the MIIO extensions, 16 pages (coredump)')
    print('Matter storage, 16 pages (coredump): entries, pages needed')
    for row in matter:
        print(f"  {row['fabrics']} fabrics: typical {row['typical']['entries']:5} entries, "
              f"{row['typical']['pages_needed']:2} pages; worst case {row['worst']['entries']:5} entries, "
              f"{row['worst']['pages_needed']:2} pages")
    print(f"  capacity with headroom: {matter[-1]['worst']['capacity']} entries of {usable_entries(16)} usable")
    gate = gate_summary()
    print(f"  reserve: {gate['reserve'][0]} entries and {GATE_ACL_ENTRIES} per fabric (floor {gate['floor']}, "
          f"internal {GATE_INTERNAL_ENTRIES}, chains {GATE_CHAIN_ENTRIES}, one commit {GATE_COMMIT_ENTRIES}); a fabric is admitted "
          f"with {GATE_ADD_ENTRIES} more and {GATE_GROWTH_ENTRIES} per fabric")
    prefix = 'ext_' if args.ext else ''
    print(f"  fabrics admitted: {gate[prefix + 'admitted_typical']} typical, "
          f"{gate[prefix + 'admitted_worst']} at their worst case")
    print('System storage, 4 pages (nvs)')
    print(f"  {system['entries']} entries; usable {system['usable']}, with headroom {system['capacity']}: "
          f"margin {system['margin']}")
    print('Device records, 5 pages (registered below minvs)')
    print(f"  {device['entries']} entries; usable {device['usable']}, with headroom {device['capacity']} "
          f"(margin {device['margin']}), journal writes refused above {device['journal_limit']} "
          f"(margin {device['journal_margin']})")


if __name__ == '__main__':
    main()
