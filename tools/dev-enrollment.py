#!/usr/bin/env python3
"""Xiaomi enrollment record for a development board, as an image of the device record range.

Test boards only. A purifier keeps the records it has: the Wi-Fi journal and the factory record
the unit drew live in the same range (docs/STORAGE_MAP.md, "Device records and Matter storage"), and writing
this image over them by cable replaces all three.

The firmware reads the record from the NVS namespace `xiaomi` of that range: the device id, the
LAN token and the MAC address the board must have, and for the Cloud client the account id. The
developer supplies them in a private JSON file:

    {"device_mac": "aa:bb:cc:dd:ee:ff", "did": 123456789, "lan_token": "<32 hex digits>",
     "account_uid": 1234567890, "cloud_region": "de"}

`cloud_region` is optional: the region of the account's Cloud server, one of the regions the
image serves (docs/XIAOMI_CLOUD.md, "Regions"). Without it the record has no region and the
firmware takes the default, de. The firmware reads the record once, when the board has no Wi-Fi
journal; this image replaces the journal, so a new image is also how a board changes region.

Never invent a device id. The device key is not part of this record: the firmware reads it from
the eFuse block where the manufacturer put it, so a board without it answers on the LAN and
cannot log in to the Cloud.

The image is exactly the range between `coredump` and `minvs` that tools/storage_layout.py
derives from the partition table, and the one command printed writes exactly that range. There
is no option for another offset or size. Nothing is read from a device, nothing is flashed.
"""
import argparse
import json
import os
from pathlib import Path
import re
import struct
import sys
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parent))
import storage_layout  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
NAMESPACE = 'xiaomi'

# ---- NVS format, version 2 (ESP-IDF nvs_flash: nvs_page.hpp, nvs_types.hpp) ----
PAGE_BYTES = 4096
ENTRY_BYTES = 32
ENTRIES_PER_PAGE = 126
PAGE_ACTIVE = 0xFFFFFFFE
NVS_VERSION = 0xFE
U8, U16, U64, BLOB_DATA, BLOB_INDEX = 0x01, 0x02, 0x08, 0x42, 0x48
NO_CHUNK = 0xFF


def _crc(data):
    """esp_rom_crc32_le(0xffffffff, data)."""
    return zlib.crc32(data, 0xFFFFFFFF) & 0xFFFFFFFF


def _entry(namespace, kind, span, chunk, key, data):
    if not 0 < len(key) < 16 or len(data) != 8:
        raise ValueError('NVS key or data field out of range')
    head = struct.pack('<BBBB', namespace, kind, span, chunk)
    tail = key.encode('ascii').ljust(16, b'\0') + data
    return head + struct.pack('<I', _crc(head + tail)) + tail


def _number(namespace, kind, key, value):
    width = kind & 0x0F
    return [_entry(namespace, kind, 1, NO_CHUNK, key, value.to_bytes(width, 'little').ljust(8, b'\xff'))]


def _blob(namespace, key, value):
    """A blob of one chunk: its data entries, then its index entry."""
    if not 0 < len(value) <= ENTRY_BYTES * (ENTRIES_PER_PAGE - 1):
        raise ValueError('blob does not fit one chunk')
    padded = value.ljust(-(-len(value) // ENTRY_BYTES) * ENTRY_BYTES, b'\xff')
    data = _entry(namespace, BLOB_DATA, 1 + len(padded) // ENTRY_BYTES, 0, key,
                  struct.pack('<HHI', len(value), 0xFFFF, _crc(value)))
    index = _entry(namespace, BLOB_INDEX, 1, NO_CHUNK, key, struct.pack('<IBBH', len(value), 1, 0, 0xFFFF))
    return [data] + [padded[i:i + ENTRY_BYTES] for i in range(0, len(padded), ENTRY_BYTES)] + [index]


def nvs_image(entries, size):
    """One active NVS page with the entries, followed by erased pages, `size` bytes in all."""
    if size % PAGE_BYTES or size < 3 * PAGE_BYTES or len(entries) > ENTRIES_PER_PAGE:
        raise ValueError('NVS needs at least three whole pages, and the record one of them')
    header = struct.pack('<IIB19s', PAGE_ACTIVE, 0, NVS_VERSION, b'\xff' * 19)
    header += struct.pack('<I', _crc(header[4:28]))
    bitmap = bytearray(b'\xff' * 32)
    for index in range(len(entries)):  # two bits per entry: 0b10 is "written"
        bitmap[index // 4] &= ~(1 << (index % 4 * 2)) & 0xFF
    page = header + bytes(bitmap) + b''.join(entries)
    return page.ljust(size, b'\xff')


# ---- The record ----
# The regions of main/deployment_region.h; tests/dev_enrollment_test.py compares the two.
REGIONS = ('de', 'i2', 'ru', 'sg', 'us')


def parse_identity(identity, enable_cloud=False):
    """(mac, did, token, uid or None, region or None) from the developer's JSON object; ValueError otherwise."""
    try:
        did, token, mac = identity['did'], identity['lan_token'], identity['device_mac']
        uid, region = identity.get('account_uid'), identity.get('cloud_region')
    except (KeyError, TypeError, AttributeError):
        raise ValueError('expected device_mac, did and lan_token') from None
    if type(did) is not int or not 0 < did <= 0xFFFFFFFFFFFFFFFF:
        raise ValueError('did must be a non-zero unsigned 64-bit integer')
    if not isinstance(token, str) or not re.fullmatch(r'[0-9a-fA-F]{32}', token):
        raise ValueError('lan_token must be 32 hexadecimal digits')
    token = bytes.fromhex(token)
    if token in (bytes(16), b'\xff' * 16):
        raise ValueError('lan_token is not a token')
    if not isinstance(mac, str) or not re.fullmatch(r'(?:[0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}', mac):
        raise ValueError('device_mac must be six colon-separated octets')
    mac = bytes.fromhex(mac.replace(':', ''))
    if mac[0] & 1 or mac == bytes(6):
        raise ValueError('device_mac is not a unicast address')
    if enable_cloud and (type(uid) is not int or not 0 < uid <= 0xFFFFFFFFFFFFFFFF):
        raise ValueError('the Cloud client needs the genuine account_uid')
    if region is not None and region not in REGIONS:
        raise ValueError('cloud_region must be one of ' + ', '.join(REGIONS))
    return mac, did, token, uid if enable_cloud else None, region


def record_entries(mac, did, token, uid, region=None):
    """The namespace and its keys, as main/miio_lan.cpp and main/wifi_broker_platform.cpp read them."""
    index = 1
    entries = _number(0, U8, NAMESPACE, index)
    entries += _number(index, U64, 'did', did) + _blob(index, 'lan_token', token) + _blob(index, 'mac', mac)
    if uid is not None:
        entries += _number(index, U8, 'cloud_enabled', 1) + _number(index, U64, 'account_uid', uid)
    if region is not None:  # the two characters, the first in the low byte
        entries += _number(index, U16, 'region', int.from_bytes(region.encode('ascii'), 'little'))
    return entries


def device_range(layout=None, table=None):
    """The one range this tool may fill: the device records, checked against the table."""
    layout = layout or storage_layout.LAYOUT
    if table is None:
        table = storage_layout.parse_csv((ROOT / layout.table).read_text())
    label = layout.places['xiaomi']
    ranges = [partition for partition in storage_layout.external_partitions(layout, table) if partition.name == label]
    if len(ranges) != 1:
        raise ValueError('the enrollment record does not live in a range registered outside the table')
    (found,) = ranges
    end = found.offset + found.size
    for partition in table:
        if found.offset < partition.offset + partition.size and partition.offset < end:
            raise ValueError(f'the device record range overlaps {partition.name}')
    for name in layout.never_written:
        if end > storage_layout.find(table, name).offset >= found.offset or name == found.name:
            raise ValueError(f'the device record range reaches {name}, which is never written')
    return found


def build(identity, enable_cloud=False, layout=None, table=None):
    """(image, range) for the developer's identity."""
    found = device_range(layout, table)
    image = nvs_image(record_entries(*parse_identity(identity, enable_cloud)), found.size)
    return image, found


def flash_command(image, found, path, layout=None, table=None):
    """The one esptool command for an image that is the device record range, whole."""
    expected = device_range(layout, table)
    if found != expected or len(image) != expected.size:
        raise ValueError('the image is not exactly the device record range')
    return f'esptool.py --chip esp32 --port "$PORT" write_flash {expected.offset:#x} {path}'


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--identity', required=True, type=Path,
                        help='private JSON: device_mac, did (uint64), lan_token (32 hex digits); optional cloud_region')
    parser.add_argument('--enable-cloud', action='store_true',
                        help='also enable the Cloud client; needs the genuine account_uid in the JSON')
    parser.add_argument('--out', required=True, type=Path, help='image to create; must not exist')
    args = parser.parse_args(argv)
    if args.out.exists():
        parser.error('Output exists; refusing to replace an identity')
    try:
        image, found = build(json.loads(args.identity.read_text()), args.enable_cloud)
        command = flash_command(image, found, args.out)
    except (ValueError, OSError) as error:
        parser.error(f'No image written: {error}')
    descriptor = os.open(args.out, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(descriptor, 'wb') as stream:
        stream.write(image)
    print(f'{args.out}: {len(image):#x} bytes for {found.offset:#x}-{found.offset + found.size - 1:#x} '
          f'({found.name}); no device was accessed or flashed.')
    print('A test board only, never a purifier. The board loses its Wi-Fi journal and draws a new factory')
    print('record at its next start. To write it by cable:')
    print('  ' + command)
    return 0


if __name__ == '__main__':
    sys.exit(main())
