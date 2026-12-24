#!/usr/bin/env python3
"""Keep every partition access of the firmware inside the storage map, and `minvs` as it was.

The storage map (main/storage_map.c) is the only source that may name a partition, look
one up or initialise NVS on one. Everything else asks the map for a label. No source at all may
call a function that writes or erases flash by partition or by address, and a partition the
layout declares never-written (`minvs`) may only appear in the map as a read-only table entry
that no function call receives; the map reads it, through a lookup of its own, for the one
migration that may call that read.

Four exceptions are spelled out call by call (EXCEPTIONS below) and nothing else passes:
the map registers the unallocated range between `coredump` and `minvs` as a partition and
erases exactly that range before its first use, with offset and size that this tool recomputes
from the partition table; the map writes and erases the MCU image partition (`mimcu`), which it
finds through its own table entry, and only the MCU image store may call those functions of the
map; the map clears the one bit that makes a record of `minvs` live, for the account that its
owner let go; and the boot health check rewrites one sector of `otadata` to select the other application
slot.

Updates of the application slots go through the esp_ota_* API with the slot that
esp_ota_get_next_update_partition() returns; that API is not restricted here.

This is a lint over the application's sources, not a proof: it does not see through macros or
into the SDK.
"""
import argparse
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import storage_layout  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
MAPS = ('main/storage_map.h', 'main/storage_map.c')

# Writes and erases that take a partition or a flash address. None is used by the firmware.
FORBIDDEN_EVERYWHERE = (
    'esp_partition_write', 'esp_partition_write_raw', 'esp_partition_erase_range',
    'esp_partition_register_external', 'esp_partition_deregister_external',
    'nvs_flash_erase', 'nvs_flash_erase_partition', 'nvs_flash_erase_partition_ptr',
    'esp_flash_write', 'esp_flash_write_encrypted', 'esp_flash_erase_region', 'esp_flash_erase_chip',
    'spi_flash_write', 'spi_flash_write_encrypted', 'spi_flash_erase_range', 'spi_flash_erase_sector',
    'esp_partition_copy', 'nvs_flash_generate_keys', 'bootloader_flash_write', 'bootloader_flash_erase_sector',
    'bootloader_flash_erase_range', 'esp_rom_spiflash_write', 'esp_rom_spiflash_erase_sector',
    'esp_rom_spiflash_erase_block', 'esp_rom_spiflash_erase_area', 'esp_rom_spiflash_erase_chip',
    # Mounting a file system on a partition formats or writes it.
    'esp_vfs_spiffs_register', 'esp_vfs_fat_spiflash_mount', 'esp_vfs_fat_spiflash_mount_rw_wl', 'wl_mount',
)
# Lookups and NVS initialisation: the storage map only.
MAP_ONLY = (
    'esp_partition_find', 'esp_partition_find_first', 'esp_partition_get', 'esp_partition_next',
    'nvs_flash_init', 'nvs_flash_init_partition', 'nvs_flash_init_partition_ptr',
    'nvs_flash_secure_init', 'nvs_flash_secure_init_partition',
    'nvs_flash_deinit', 'nvs_flash_deinit_partition',
    # The whole table entry of a role, with its label: nothing outside the map needs it;
    # storage_map_nvs_label() serves every NVS user and the MCU image store has its own calls.
    'storage_map_place',
)
# The raw flash of the MCU image partition: the MCU image store only.
MCU_STORE = 'main/stm32_update_store.c'
STORE_ONLY = ('storage_map_mcu_images_read', 'storage_map_mcu_images_write', 'storage_map_mcu_images_erase')
# The read of `minvs`: the migration of the stock settings, at the Wi-Fi broker's first start only,
# and the model's name, in the image that has to find it.
STOCK_READER = ('main/wifi_broker_platform.cpp', 'main/purifier_select.c')
STOCK_ONLY = ('storage_map_stock_records_read',)
STOCK_WRITER = 'main/wifi_broker_platform.cpp'
# NVS calls whose first argument is a partition label: it must come from the map.
LABELLED = ('nvs_open_from_partition', 'nvs_get_stats', 'nvs_entry_find')
LABEL_SOURCE = 'storage_map_nvs_label('

# A string literal, or a comment: matched together so that comment markers inside a string and
# quotes inside a comment are not misread.
TOKEN = re.compile(r'"(?:[^"\\\n]|\\.)*"|//[^\n]*|/\*.*?\*/', re.DOTALL)
PROTECTED_SUBTYPES = re.compile(r'\b0[xX][fF][eE]\b')
STRING = re.compile(r'"((?:[^"\\\n]|\\.)*)"')
PLACE = re.compile(r'storage_place_t\s+(\w+)\s*=\s*\{([^}]*)\}')


STORAGE_MAP = 'main/storage_map.c'
BOOT_HEALTH = 'main/boot_health.c'
OTADATA = 'otadata'  # the one variable that holds the otadata partition there
# The one variable that holds the registered range, and the names of its offset and size.
REGISTERED, RANGE_OFFSET, RANGE_BYTES = 'device_partition', 'DEVICE_OFFSET', 'DEVICE_BYTES'
# The one variable that holds the MCU image partition in each function of the map that uses it,
# the table entry it is looked up with, and the only two texts that may be assigned to it.
MCU_PARTITION, MCU_PLACE = 'mcu_partition', 'mcu_images'
MCU_SOURCES = (
    'esp_partition_find_first((esp_partition_type_t){0}.type,(esp_partition_subtype_t){0}.subtype,{0}.label)'.format(MCU_PLACE),
    'mcu_images_at(offset,size,&error)',
)
# Calls of otherwise forbidden functions that are allowed, per file: the exact argument texts
# (whitespace removed), each for one call. Anything else is reported.
EXCEPTIONS = {
    STORAGE_MAP: {
        'esp_partition_register_external': (re.compile(
            r'NULL,' + RANGE_OFFSET + ',' + RANGE_BYTES + r',(\w+)\.label,\(esp_partition_type_t\)\1\.type,'
            r'\(esp_partition_subtype_t\)\1\.subtype,&' + REGISTERED),),
        'esp_partition_erase_range': (re.compile(REGISTERED + ',0,' + RANGE_BYTES),
                                      re.compile(MCU_PARTITION + ',offset,size')),
        # One bit of the stock settings: the record of a value its owner let go.
        'esp_partition_write': (re.compile(MCU_PARTITION + ',offset,data,size'),
                                re.compile(r'stock_partition,offset\+2,&retired,1')),
    },
    # Selecting the other application slot (docs/BOOT_HEALTH.md): one sector of `otadata`, found
    # by type and subtype, erased and written with the planned entry.
    BOOT_HEALTH: {
        'esp_partition_find_first': (re.compile(r'ESP_PARTITION_TYPE_DATA,ESP_PARTITION_SUBTYPE_DATA_OTA,NULL'),),
        'esp_partition_erase_range': (re.compile(OTADATA + r',plan\.sector\*' + OTADATA + r'->erase_size,'
                                                 + OTADATA + r'->erase_size'),),
        'esp_partition_write': (re.compile(OTADATA + r',plan\.sector\*' + OTADATA + r'->erase_size,plan\.entry,'
                                           r'sizeof\(plan\.entry\)'),),
    },
}
DEFINE = re.compile(r'^[ \t]*#[ \t]*define[ \t]+(\w+)[ \t]+(.+?)[ \t]*$', re.MULTILINE)


def partition_labels(root=ROOT):
    """Every partition name of the layout, with the range registered outside the table, except
    `test`, which is also an ordinary word."""
    layout = storage_layout.LAYOUT
    labels = {partition.name for partition in storage_layout.parse_csv((root / layout.table).read_text())}
    labels.update(external.name for external in layout.external)
    return labels - {'test'}


def registered_range(root=ROOT):
    """(offset, size) of the range the map may register, from the partition table."""
    layout = storage_layout.LAYOUT
    (partition,) = storage_layout.external_partitions(layout, storage_layout.parse_csv((root / layout.table).read_text()))
    return partition.offset, partition.size


def constant(code, name, depth=0):
    """Value of an object-like macro made of integers, other such macros, + - * / and brackets."""
    definitions = dict(DEFINE.findall(code))
    if name not in definitions or depth > 8:
        raise ValueError(f'{name} is not a plain constant')
    text = definitions[name]
    if not re.fullmatch(r'[\w\s()+\-*/]+', text):
        raise ValueError(f'{name} is not a plain constant')
    text = re.sub(r'\b[A-Za-z_]\w*\b', lambda match: str(constant(code, match.group(0), depth + 1)), text)
    text = re.sub(r'\b(0[xX][0-9a-fA-F]+|\d+)[uUlL]*\b', lambda match: str(int(match.group(1), 0)), text)
    return int(eval(text.replace('/', '//'), {'__builtins__': {}}))  # digits and operators only, checked above


def _arguments(rest):
    """Text of a call's arguments, without whitespace, up to the matching parenthesis."""
    depth = 1
    for position, character in enumerate(rest):
        depth += (character == '(') - (character == ')')
        if not depth:
            return re.sub(r'\s+', '', rest[:position])
    return None


def never_written():
    return set(storage_layout.LAYOUT.never_written)


def _blank(match):
    text = match.group(0)
    return text if text.startswith('"') else re.sub(r'[^\n]', ' ', text)


def _calls(code, name):
    """(offset, text after the opening parenthesis) of every call of a function."""
    return [(match.start(), code[match.end():]) for match in re.finditer(r'(?<![\w.>])' + re.escape(name) + r'\s*\(', code)]


def findings(text, is_map, labels, protected, relative=None, expected_range=None):
    """(line number, problem) for one source text. `relative` is the path of the source, which
    decides the exceptions it may use; `expected_range` is registered_range()."""
    code = TOKEN.sub(_blank, text)
    found = []

    def report(offset, problem):
        found.append((code.count('\n', 0, offset) + 1, problem))

    exceptions = EXCEPTIONS.get(relative, {})

    def excepted(name, problem):
        """Every call of `name` must be one of the file's exceptions, each used once."""
        unused = list(exceptions.get(name, ()))
        for offset, rest in _calls(code, name):
            arguments = _arguments(rest)
            match = next((pattern for pattern in unused if arguments is not None and pattern.fullmatch(arguments)), None)
            if match is not None:
                unused.remove(match)
            elif arguments is not None and any(pattern.fullmatch(arguments) for pattern in exceptions.get(name, ())):
                report(offset, f'{name}() may be called once with these arguments in {relative}')
            else:
                report(offset, problem)

    for name in FORBIDDEN_EVERYWHERE:
        excepted(name, f'{name}() writes or erases flash outside the application slots')
    if relative == STORAGE_MAP:
        # The registered range is the gap the partition table leaves, and nothing else.
        try:
            actual = constant(code, RANGE_OFFSET), constant(code, RANGE_BYTES)
        except (ValueError, SyntaxError, ZeroDivisionError, RecursionError) as error:
            actual = None
            report(0, f'the registered range is not a plain constant: {error}')
        if actual is not None and actual != expected_range:
            report(0, f'the registered range {actual[0]:#x}+{actual[1]:#x} is not the unallocated flash of the table')
        for name in (RANGE_OFFSET, RANGE_BYTES):
            if len(re.findall(r'#\s*define\s+' + name + r'\b', code)) != 1 or re.search(r'#\s*undef\s+' + name + r'\b', code):
                report(0, f'{name} must be defined once')
        # Its pointer comes from the registration alone.
        for match in re.finditer(r'\b' + REGISTERED + r'\b\s*(?:=(?!=)|\+\+|--|[-+*/|&^]=)', code):
            report(match.start(), f'{REGISTERED} may only be set by esp_partition_register_external()')
        if len(re.findall(r'&\s*' + REGISTERED + r'\b', code)) > 1:
            report(0, f'the address of {REGISTERED} may only be passed to esp_partition_register_external()')
        if len(re.findall(r'\*\s*' + REGISTERED + r'\s*[;,)=]', code)) > 1:
            report(0, f'{REGISTERED} must be declared once')
        # The MCU image partition comes from the lookup of its own table entry, and from nowhere
        # else; that entry is not a never-written one (checked below for every entry).
        for match in re.finditer(r'\b' + MCU_PARTITION + r'\b\s*(=(?!=)\s*([^;]*);|\+\+|--|[-+*/|&^]=)', code):
            if match.group(2) is None or re.sub(r'\s+', '', match.group(2)) not in MCU_SOURCES:
                report(match.start(), f'{MCU_PARTITION} may only be the lookup of the MCU image partition')
        if re.search(r'&\s*' + MCU_PARTITION + r'\b', code):
            report(0, f'the address of {MCU_PARTITION} may not be taken')
        if len(re.findall(re.escape(MCU_SOURCES[0]), re.sub(r'\s+', '', code))) != 1:
            report(0, 'the MCU image partition must be looked up in one place')
    if relative == BOOT_HEALTH:
        # The partition it writes is the one it looked up as otadata, and no other.
        assignments = re.findall(r'\b' + OTADATA + r'\b\s*=(?!=)\s*([^;]*);', code)
        if len(assignments) != 1 or not re.fullmatch(
                r'esp_partition_find_first\(' + exceptions['esp_partition_find_first'][0].pattern + r'\)',
                re.sub(r'\s+', '', assignments[0])):
            report(0, f'{OTADATA} must be set once, by the lookup of the otadata partition')
        if re.search(r'&\s*' + OTADATA + r'\b', code):
            report(0, f'the address of {OTADATA} may not be taken')
    if not is_map:
        for name in MAP_ONLY:
            excepted(name, f'{name}() belongs in the storage map (main/storage_map.h)')
        if relative != MCU_STORE:
            for name in STORE_ONLY:
                for offset, _ in _calls(code, name):
                    report(offset, f'{name}() belongs to the MCU image store ({MCU_STORE})')
        if relative != STOCK_WRITER and re.search(r'\bstorage_map_stock_record_retire\b', code):
            report(0, f'storage_map_stock_record_retire() belongs to the account in {STOCK_WRITER}')
        if relative not in STOCK_READER:
            for name in STOCK_ONLY:
                for offset, _ in _calls(code, name):
                    report(offset, f'{name}() belongs to the migration in {STOCK_READER[0]}')
        for match in STRING.finditer(code):
            if match.group(1) in labels:
                report(match.start(), f'partition label "{match.group(1)}" outside the storage map')
    for name in LABELLED:
        for offset, rest in _calls(code, name):
            if not rest.lstrip().startswith(LABEL_SOURCE):
                report(offset, f'{name}() must take its partition from storage_map_nvs_label()')
    if is_map:
        for match in PLACE.finditer(code):
            variable, body = match.group(1), match.group(2)
            if not any(f'"{label}"' in body for label in protected):
                continue
            if 'STORAGE_READ_ONLY' not in body:
                report(match.start(), f'{variable} names a never-written partition without STORAGE_READ_ONLY')
            uses = [use.start() for use in re.finditer(r'\b' + re.escape(variable) + r'\b', code)
                    if use.start() != match.start(1)]
            for use in uses:
                statement = re.split(r'[;{}:]', code[:use])[-1]
                if not re.fullmatch(r'\s*return\s*&\s*', statement):
                    report(use, f'{variable} (never written) may only be returned by storage_map_place()')
        # The subtype of the never-written partition: once as a constant, once in its entry.
        subtype_names = [match.group(1) for match in re.finditer(r'#define\s+(\w+)\s+0[xX][fF][eE]\b', code)]
        if len(PROTECTED_SUBTYPES.findall(code)) > len(subtype_names):
            report(0, 'subtype 0xFE may only appear as the named constant of the never-written partition')
        for name in subtype_names:
            if len(re.findall(r'\b' + re.escape(name) + r'\b', code)) > 2:
                report(0, f'{name} may only be used in the read-only table entry')
        for label in protected:
            if sum(1 for match in STRING.finditer(code) if match.group(1) == label) > 1:
                report(0, f'"{label}" must appear once, in its read-only table entry')
    return sorted(found)


def firmware_sources(root=ROOT):
    """Sources compiled into the firmware; host-only test code is not."""
    for directory in ('main', 'components', 'products', 'robot/main'):
        for path in sorted((root / directory).rglob('*')):
            if path.suffix in ('.c', '.cpp', '.h') and 'test' not in path.relative_to(root).parts:
                yield path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.parse_args()
    labels, protected, expected_range = partition_labels(), never_written(), registered_range()
    paths = list(firmware_sources())
    failures = 0
    for path in paths:
        relative = path.relative_to(ROOT).as_posix()
        for number, problem in findings(path.read_text(), relative in MAPS, labels, protected, relative, expected_range):
            print(f'{relative}:{number}: {problem}')
            failures += 1
    missing = [name for name in MAPS if not (ROOT / name).is_file()]
    if missing:
        raise SystemExit('Missing storage map: ' + ', '.join(missing))
    if failures:
        raise SystemExit(f'{failures} storage access problem(s); see {Path(__file__).name}')
    print(f'storage access: {len(paths)} firmware sources reach partitions through the storage map only')


if __name__ == '__main__':
    main()
