"""Image and static-memory accounting shared by the firmware verifier and its tests."""
import re

# The application slot of the stock layout, 0x160000 bytes (docs/SIZE_BUDGET.md).
# tools/storage_layout.py reads the same figure from the partition table.
STOCK_SLOT_BYTES = 0x160000
# A signed image is padded so that, with the 68-byte version 1 signature block appended, it
# ends 12 bytes before a 64 KiB boundary: its size only changes in 64 KiB steps.
SIGNATURE_STEP_BYTES = 0x10000
SIGNATURE_TAIL_BYTES = 12
SIGNATURE_BLOCK_BYTES = 68


def largest_signed(slot_bytes=STOCK_SLOT_BYTES):
    """Largest signed image size the padding rule can produce that still fits the slot."""
    return (slot_bytes + SIGNATURE_TAIL_BYTES) // SIGNATURE_STEP_BYTES * SIGNATURE_STEP_BYTES - SIGNATURE_TAIL_BYTES


def parse_size_summary(text):
    """Read `idf.py size` output: static DRAM and IRAM use and the raw image size.

    Fails when a figure is missing or ambiguous, so a changed report format cannot pass
    as a measurement.
    """
    found = {}
    for line in text.splitlines():
        cells = [cell.strip() for cell in re.split(r'[│|┃]', line)]
        if len(cells) >= 6 and cells[1] in ('DRAM', 'IRAM'):
            name = cells[1].lower()
            if name in found:
                raise ValueError(f'Size report lists {cells[1]} twice')
            try:
                used, total = int(cells[2]), int(cells[5])
            except ValueError as error:
                raise ValueError(f'Size report has a malformed {cells[1]} row') from error
            if not 0 < used <= total:
                raise ValueError(f'Size report has an impossible {cells[1]} row')
            found[name] = (used, total)
    totals = re.findall(r'^Total image size:\s*([0-9]+) bytes', text, re.MULTILINE)
    if len(totals) != 1 or 'dram' not in found or 'iram' not in found:
        raise ValueError('Size report lacks DRAM, IRAM or the total image size')
    return {'raw_image_bytes': int(totals[0]),
            'static_dram_bytes': found['dram'][0], 'dram_bytes': found['dram'][1],
            'static_iram_bytes': found['iram'][0], 'iram_bytes': found['iram'][1]}


def budget(signed_bytes, raw_bytes, slot_bytes=STOCK_SLOT_BYTES):
    """Headroom of a signed image in the slot, and of the raw image below the padding steps.

    The raw image size is the sum of the loaded sections; the file adds a few hundred bytes of
    headers, alignment and digest before padding, so the two raw margins are approximate.
    """
    if (signed_bytes + SIGNATURE_TAIL_BYTES) % SIGNATURE_STEP_BYTES or not 0 < raw_bytes < signed_bytes:
        raise ValueError('Signed image size does not follow the 64 KiB padding rule')
    limit = largest_signed(slot_bytes)
    return {'stock_slot_bytes': slot_bytes,
            'stock_slot_largest_signed_bytes': limit,
            'stock_slot_headroom_bytes': limit - signed_bytes,
            'raw_growth_before_slot_limit_bytes': limit - SIGNATURE_BLOCK_BYTES - raw_bytes,
            'raw_growth_before_next_step_bytes': signed_bytes - SIGNATURE_BLOCK_BYTES - raw_bytes}


def check_slot(signed_bytes):
    if signed_bytes > STOCK_SLOT_BYTES:
        raise ValueError(f'Signed app is {signed_bytes} bytes: {signed_bytes - STOCK_SLOT_BYTES} over the '
                         f'{STOCK_SLOT_BYTES}-byte stock application slot')


def linked_symbols(map_text, names):
    """Which of the named symbols the link kept, according to a GNU ld map file.

    Sections the linker discarded are listed before the memory map and do not count.
    """
    marker = 'Linker script and memory map'
    if marker not in map_text:
        raise ValueError('Not a linker map')
    kept = map_text.split(marker, 1)[1]
    return {name for name in names
            if re.search(r'^\s+0x[0-9a-fA-F]+\s+' + re.escape(name) + r'\s*$', kept, re.MULTILINE)}
