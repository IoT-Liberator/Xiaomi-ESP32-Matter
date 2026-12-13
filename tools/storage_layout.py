"""The partition layout the image is built for, as the build and its checks see it: the
manufacturer's table, which stays on the unit.

main/storage_map.c is the firmware's side of the same facts; tests/storage_layout_test.py
compiles it and compares it with this module, and tools/verify-firmware.py compares a finished
build with it.
"""
from collections import namedtuple
import re
import struct

Partition = namedtuple('Partition', ('name', 'type', 'subtype', 'offset', 'size'))
Layout = namedtuple('Layout', ('table', 'kconfig', 'places', 'never_written', 'external'))
# A flash range outside the partition table that the firmware registers at start-up as a
# partition of its own: everything between the end of `after` and the start of `before`.
External = namedtuple('External', ('name', 'type', 'subtype', 'after', 'before'))

TYPES = {'app': 0x00, 'data': 0x01}
SUBTYPES = {
    0x00: {'factory': 0x00, 'test': 0x20, **{f'ota_{slot}': 0x10 + slot for slot in range(16)}},
    0x01: {'ota': 0x00, 'phy': 0x01, 'nvs': 0x02, 'coredump': 0x03, 'nvs_keys': 0x04},
}
FLASH_BYTES = 0x400000
TABLE_END = 0x9000  # bootloader, then the table itself at 0x8000

# Kconfig option that carries the partition label of each storage role (main/storage_map.h).
# Roles without an option are served by application code through the storage map alone.
ROLE_OPTIONS = {
    'factory': 'CONFIG_CHIP_FACTORY_NAMESPACE_PARTITION_LABEL',
    'matter_config': 'CONFIG_CHIP_CONFIG_NAMESPACE_PARTITION_LABEL',
    'matter_counters': 'CONFIG_CHIP_COUNTERS_NAMESPACE_PARTITION_LABEL',
    'matter_kvs': 'CONFIG_CHIP_KVS_NAMESPACE_PARTITION_LABEL',
    'matter_attributes': 'CONFIG_ESP_MATTER_NVS_PART_NAME',
}
# Order of storage_role_t.
ROLES = ('system', 'wifi_journal', 'factory', 'xiaomi', 'matter_config', 'matter_counters',
         'matter_kvs', 'matter_attributes', 'mcu_images', 'stock_records')


def _layout(table, places, never_written=(), extra=(), external=()):
    kconfig = {'CONFIG_PARTITION_TABLE_CUSTOM': 'y',
               'CONFIG_PARTITION_TABLE_CUSTOM_FILENAME': f'"{table}"',
               'CONFIG_PARTITION_TABLE_FILENAME': f'"{table}"',
               'CONFIG_PARTITION_TABLE_OFFSET': '0x8000'}
    kconfig.update({option: f'"{places[role]}"' for role, option in ROLE_OPTIONS.items()})
    kconfig.update(extra)
    return Layout(table, kconfig, places, tuple(never_written), tuple(external))


LAYOUT = _layout('partitions-stock.csv', {
    'system': 'nvs', 'wifi_journal': 'devrec', 'factory': 'devrec', 'xiaomi': 'devrec',
    'matter_config': 'coredump', 'matter_counters': 'coredump', 'matter_kvs': 'coredump',
    'matter_attributes': 'coredump', 'mcu_images': 'mimcu', 'stock_records': 'minvs'},
    never_written=('minvs',),
    # The device records use the flash the table leaves unallocated below `minvs`.
    external=(External('devrec', 0x01, 0x02, after='coredump', before='minvs'),),
    # `coredump` is Matter's storage: the image must not write core dumps to flash.
    # The attestation chain is the common test chain of the image (docs/FACTORY_DATA.md).
    extra={'CONFIG_ESP_COREDUMP_ENABLE_TO_NONE': 'y', 'CONFIG_CUSTOM_DAC_PROVIDER': 'y',
           'CONFIG_FACTORY_PARTITION_DAC_PROVIDER': 'n'})

# The manufacturer's table (docs/STORAGE_MAP.md). partitions-stock.csv must say exactly this.
STOCK_TABLE = (
    Partition('nvs', 0x01, 0x02, 0x9000, 0x4000),
    Partition('otadata', 0x01, 0x00, 0xD000, 0x2000),
    Partition('phy_init', 0x01, 0x01, 0xF000, 0x1000),
    Partition('miio_fw1', 0x00, 0x10, 0x10000, 0x160000),
    Partition('miio_fw2', 0x00, 0x11, 0x170000, 0x160000),
    Partition('test', 0x00, 0x20, 0x2D0000, 0x13000),
    Partition('mimcu', 0x01, 0xFD, 0x2E3000, 0x100000),
    Partition('coredump', 0x01, 0x03, 0x3E3000, 0x10000),
    Partition('minvs', 0x01, 0xFE, 0x3F8000, 0x4000),
)


def _number(text, names=None):
    text = text.strip()
    if names is not None and text in names:
        return names[text]
    return int(text, 0)


def parse_csv(text):
    """Read a partition table in the ESP-IDF CSV form. Offsets and sizes must be explicit."""
    table = []
    for line in text.splitlines():
        line = line.split('#', 1)[0].strip()
        if not line:
            continue
        cells = [cell.strip() for cell in line.split(',')]
        if len(cells) < 5 or any(cells[5:]):
            raise ValueError(f'Unsupported partition line: {line}')
        kind = _number(cells[1], TYPES)
        table.append(Partition(cells[0], kind, _number(cells[2], SUBTYPES.get(kind, {})),
                               _number(cells[3]), _number(cells[4])))
    return check_table(table)


def parse_binary(blob):
    """Read the partition table a build produced (partition-table.bin)."""
    table = []
    for position in range(0, len(blob) - 31, 32):
        entry = blob[position:position + 32]
        if entry[:2] != b'\xaa\x50':
            break  # checksum entry or erased flash: end of the partition entries
        kind, subtype, offset, size, label, flags = struct.unpack('<2xBBII16sI', entry)
        if flags:
            raise ValueError('Partition flags are not expected')
        table.append(Partition(label.rstrip(b'\0').decode('ascii'), kind, subtype, offset, size))
    return check_table(table)


def check_table(table):
    names = [partition.name for partition in table]
    if not table or len(set(names)) != len(names):
        raise ValueError('Empty partition table or duplicate partition name')
    end = TABLE_END
    for partition in sorted(table, key=lambda item: item.offset):
        if partition.offset < end or partition.size <= 0 or (partition.offset | partition.size) & 0xFFF:
            raise ValueError(f'Partition {partition.name} overlaps, is empty or is not sector aligned')
        end = partition.offset + partition.size
    if end > FLASH_BYTES:
        raise ValueError('Partition table exceeds the 4 MiB flash')
    return tuple(table)


def find(table, name):
    for partition in table:
        if partition.name == name:
            return partition
    raise ValueError(f'No partition named {name}')


def app_slot_bytes(table):
    """Size of an application slot: the OTA slots, which must be equal."""
    sizes = {partition.size for partition in table
             if partition.type == 0x00 and 0x10 <= partition.subtype < 0x20}
    if len(sizes) != 1:
        raise ValueError('The table needs OTA application slots of one size')
    return sizes.pop()


def external_partitions(layout, table):
    """The ranges the layout registers outside its table, as partitions with offset and size.

    Each is exactly the gap between two neighbours of the table. It fails when the gap is not
    there: the neighbours are not adjacent in the table, they touch, or a name is already taken.
    """
    ordered = sorted(table, key=lambda item: item.offset)
    result = []
    for external in layout.external:
        below, above = find(table, external.after), find(table, external.before)
        if any(partition.name == external.name for partition in table):
            raise ValueError(f'{external.name} is a partition of the table and cannot be registered')
        if ordered.index(above) != ordered.index(below) + 1:
            raise ValueError(f'{external.after} and {external.before} are not neighbours in the table')
        start, end = below.offset + below.size, above.offset
        if end <= start or (start | end) & 0xFFF:
            raise ValueError(f'No unallocated flash between {external.after} and {external.before}')
        result.append(Partition(external.name, external.type, external.subtype, start, end - start))
    for partition in result:
        if partition.name in layout.never_written or any(
                partition.offset < other.offset + other.size and other.offset < partition.offset + partition.size
                for other in table):
            raise ValueError(f'{partition.name} overlaps the partition table')
    return tuple(result)


def check_places(layout, table):
    """Every role's partition exists, and NVS-labelled SDK roles do not point at a read-only one."""
    known = tuple(table) + external_partitions(layout, table)
    for role in ROLES:
        label = layout.places[role]
        if label is not None:
            find(known, label)
    for option, value in layout.kconfig.items():
        if value.strip('"') in layout.never_written:
            raise ValueError(f'{option} points at a partition that must never be written')


# ---- The MCU image store (main/stm32_update_store.h) ----
# Its partition, the limits of what it holds, and the figures the firmware source must state:
# sector 0 is the label, then three slots, each one header sector followed by its content.
MCU_STORE_HEADER = 'main/stm32_update_store.h'
MCU_IMAGE_MAX = 0x34000   # the STM32's primary slot (docs/rust-rewrite/STOCK_BOOTLOADER.md, section 2)
MCU_IMAGE_MIN = 0x1001    # the stock bootloader's staging threshold
MCU_EEPROM_BYTES = 0x2000  # FT24C64A
SECTOR_BYTES = 0x1000


def mcu_store_slots(header_text):
    """{name: (offset of the header sector, capacity of the content)} from the firmware header."""
    def value(name):
        match = re.search(r'^#define\s+' + name + r'\s+(0[xX][0-9a-fA-F]+|\d+)[uU]?\b', header_text, re.MULTILINE)
        if not match:
            raise ValueError(f'{MCU_STORE_HEADER} does not define {name}')
        return int(match.group(1), 0)
    if (value('STM32_UPDATE_IMAGE_MAX'), value('STM32_UPDATE_IMAGE_MIN'), value('STM32_UPDATE_EEPROM_BYTES')) != (
            MCU_IMAGE_MAX, MCU_IMAGE_MIN, MCU_EEPROM_BYTES):
        raise ValueError('The MCU image store does not hold what the MCU takes')
    return {'app': (value('STM32_UPDATE_APP_OFFSET'), MCU_IMAGE_MAX),
            'stock': (value('STM32_UPDATE_STOCK_OFFSET'), MCU_IMAGE_MAX),
            'eeprom': (value('STM32_UPDATE_EEPROM_OFFSET'), MCU_EEPROM_BYTES),
            'end': (value('STM32_UPDATE_STORE_END'), 0)}


def mcu_store_problems(layout, table, header_text):
    """Why the store of the firmware header does not fit the partition the layout gives it."""
    try:
        partition = find(table, layout.places['mcu_images'])
        slots = mcu_store_slots(header_text)
    except ValueError as error:
        return [str(error)]
    problems = []
    if partition.name in layout.never_written or any(external.name == partition.name for external in layout.external):
        problems.append(f'{partition.name} is not a partition the store may write')
    if [role for role, label in layout.places.items() if label == partition.name] != ['mcu_images']:
        problems.append(f'{partition.name} is shared with another role')
    position = SECTOR_BYTES  # after the label
    for name in ('app', 'stock', 'eeprom'):
        offset, capacity = slots[name]
        if offset != position or (offset | capacity) % SECTOR_BYTES:
            problems.append(f'the {name} slot does not follow the one before it on a sector boundary')
        position = offset + SECTOR_BYTES + capacity
    if slots['end'][0] != position or position > partition.size:
        problems.append(f'the store ends at {position:#x}, the partition has {partition.size:#x} bytes')
    return problems


def fragment_values(text):
    """Assignments of a Kconfig fragment as {option: value}."""
    values = {}
    for line in text.splitlines():
        line = line.strip()
        if line.startswith('CONFIG_') and '=' in line:
            option, value = line.split('=', 1)
            values[option] = value
    return values


def config_problems(layout, effective_text):
    """Lines of the effective configuration that contradict the layout."""
    effective = fragment_values(effective_text)
    # An option that must be off is off when it is absent, or written as "=n" in a fragment.
    problems = [f'{option} is {effective.get(option, "not set")}, the layout needs {value}'
                for option, value in layout.kconfig.items()
                if _plain(effective.get(option, 'n' if value == 'n' else None)) != _plain(value)]
    if 'coredump' in layout.places.values() and effective.get('CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH') == 'y':
        problems.append('CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH would overwrite the Matter storage in coredump')
    for option, value in effective.items():
        if value.strip('"') in layout.never_written:
            problems.append(f'{option} names {value}, which must never be written')
    return problems


def _plain(value):
    if value is None:
        return None
    try:
        return str(int(value, 0))
    except ValueError:
        return value


# How a new image is confirmed or given up (main/boot_health.h, docs/BOOT_HEALTH.md): by the
# application itself, because the bootloader on the unit is the manufacturer's and promises
# nothing. The functions of that check, and the registration of the device record range, must be
# in the link.
APPLICATION_HEALTH_SYMBOLS = ('boot_health_core_begin', 'boot_health_core_storage_ready', 'boot_health_core_tick',
                              'boot_health_core_fail', 'boot_image_bootable', 'boot_otadata_plan')
# The storage map registers the device records outside the table.
EXTERNAL_SYMBOLS = ('esp_partition_register_external',)


def boot_confirmation_problems(linked):
    """`linked`: which of APPLICATION_HEALTH_SYMBOLS + EXTERNAL_SYMBOLS the image contains."""
    return [f'{name} is not linked' for name in APPLICATION_HEALTH_SYMBOLS + EXTERNAL_SYMBOLS if name not in linked]


# ---- The gate in front of Matter's NVS partition (main/matter_store_gate.c) ----
# The C interface of nvs_flash that stores a value, and the calls that tie a handle to its
# partition and namespace. The linker must redirect every one of them.
GATE_WRAPPED = ('nvs_open', 'nvs_open_from_partition', 'nvs_close', 'nvs_set_i8', 'nvs_set_u8', 'nvs_set_i16',
                'nvs_set_u16', 'nvs_set_i32', 'nvs_set_u32', 'nvs_set_i64', 'nvs_set_u64', 'nvs_set_str', 'nvs_set_blob')
# Kconfig options the reserve of main/matter_store_rule.h was computed for (tools/nvs_sizing.py).
# The limits that are C macros of the SDK are static assertions in main/matter_lifecycle.cpp.
GATE_KCONFIG = {'CONFIG_MAX_FABRICS': '8', 'CONFIG_MAX_GROUP_KEYS_PER_FABRIC': '3',
                'CONFIG_MAX_GROUPS_PER_FABRIC_PER_ENDPOINT': '4', 'CONFIG_ESP_MATTER_MAX_DYNAMIC_ENDPOINT_COUNT': '6',
                'CONFIG_ENABLE_PERSIST_SUBSCRIPTIONS': 'y', 'CONFIG_ESP_MATTER_ENABLE_DATA_MODEL': 'y'}
# The image built with the MIIO extensions (docs/AUTO_CURVE.md, "Matter endpoints"): 13 endpoints, so 48 groups
# per fabric instead of the 20 above (tools/nvs_sizing.py).
GATE_KCONFIG_EXT = dict(GATE_KCONFIG, CONFIG_ESP_MATTER_MAX_DYNAMIC_ENDPOINT_COUNT='13')
# Options that would add a writer the classification does not know.
GATE_KCONFIG_OFF = ('CONFIG_ENABLE_ICD_SERVER', 'CONFIG_ENABLE_ROTATING_DEVICE_ID', 'CONFIG_NVS_LEGACY_DUP_KEYS_COMPATIBILITY',
                    'CONFIG_NVS_ENCRYPTION')


def gate_wrapped_symbols(cmake_text):
    """The symbols main/CMakeLists.txt redirects to the gate; they must be exactly GATE_WRAPPED."""
    match = re.search(r'foreach\(symbol\s+([^)]*)\)\s*target_link_libraries\(\$\{COMPONENT_LIB\} INTERFACE '
                      r'"-Wl,--wrap=\$\{symbol\}"\)', cmake_text)
    if not match:
        raise ValueError('main/CMakeLists.txt does not redirect the NVS interface to the storage gate')
    found = tuple(match.group(1).split())
    if sorted(found) != sorted(GATE_WRAPPED):
        raise ValueError('main/CMakeLists.txt redirects ' + ' '.join(found) + '; the storage gate needs ' + ' '.join(GATE_WRAPPED))
    return found


def gate_config_problems(effective_text):
    """Lines of the effective configuration for which the reserve was not computed."""
    effective = fragment_values(effective_text)
    expected = GATE_KCONFIG_EXT if effective.get('CONFIG_MCU_MIIO_EXT') == 'y' else GATE_KCONFIG
    problems = [f'{option} is {effective.get(option, "not set")}; the reserve of Matter storage was computed for {value}'
                for option, value in expected.items() if _plain(effective.get(option)) != _plain(value)]
    problems += [f'{option} is set and adds a writer of Matter storage that is not classified'
                 for option in GATE_KCONFIG_OFF if effective.get(option) == 'y']
    return problems


# Wrappers no image can do without: every store of a blob and the bookkeeping of handles.
GATE_ALWAYS_LINKED = ('nvs_open_from_partition', 'nvs_close', 'nvs_set_blob', 'nvs_set_u32')


def gate_link_problems(linked):
    """Calls of the NVS interface that are in the image without the gate's wrapper. `linked`: the
    symbols of GATE_WRAPPED and of their __wrap_ counterparts that the link kept. A call nothing
    in the image uses is discarded together with its wrapper, and is no way around the gate."""
    return sorted(name for name in GATE_WRAPPED
                  if (name in linked or name in GATE_ALWAYS_LINKED) and '__wrap_' + name not in linked)


# Where the Matter factory data come from (main/matter_factory.h, docs/FACTORY_DATA.md): the unit
# draws its commissioning record itself and presents the common test attestation chain compiled
# into the image. The attestation provider that must be selected, the one that must not be, and
# the symbols the link must contain. Every symbol is referenced from another source file, so the
# linker keeps it by name when it is used at all.
ATTESTATION_SYMBOLS = ('attestation_common_dac', 'attestation_common_pai', 'attestation_common_cd',
                       'attestation_common_dac_public_key', 'attestation_common_dac_private_key')
RECORD_SYMBOLS = ('factory_record_start', 'factory_record_read', 'factory_record_compute_verifier',
                  'factory_entropy_open', 'factory_entropy_fill', 'factory_entropy_close',
                  'bootloader_random_enable', 'bootloader_random_disable', 'onboarding_qr', 'onboarding_manual')
ATTESTATION_PROVIDER = 'CONFIG_CUSTOM_DAC_PROVIDER'
# Providers that read a certificate and key some tool wrote to the unit, or the SDK's example.
OTHER_ATTESTATION_PROVIDERS = ('CONFIG_FACTORY_PARTITION_DAC_PROVIDER', 'CONFIG_EXAMPLE_DAC_PROVIDER',
                               'CONFIG_SEC_CERT_DAC_PROVIDER')


def factory_data_problems(effective_text, linked, image=None, common_key=None):
    """`linked`: which of ATTESTATION_SYMBOLS + RECORD_SYMBOLS the image contains.

    With `image` (the application binary) and `common_key` (the private key of the common chain),
    the bytes of the key are looked for as well, whatever a symbol is called: the image must
    present the chain it was verified with.
    """
    effective = fragment_values(effective_text)
    problems = []
    if effective.get(ATTESTATION_PROVIDER) != 'y':
        problems.append(f'{ATTESTATION_PROVIDER} is not set')
    for option in OTHER_ATTESTATION_PROVIDERS:
        if effective.get(option) == 'y':
            problems.append(f'{option} is set: not an attestation source of this firmware')
    problems += [f'{name} is not linked' for name in ATTESTATION_SYMBOLS + RECORD_SYMBOLS if name not in linked]
    if image is not None:
        if not common_key or len(common_key) != 32:
            problems.append('The key of the common attestation chain is not known')
        elif common_key not in image:
            problems.append('The image lacks the private key of the common attestation chain')
    return problems
