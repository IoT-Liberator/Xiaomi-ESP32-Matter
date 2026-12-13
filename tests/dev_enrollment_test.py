"""tools/dev-enrollment.py: the image is the device record range and nothing else, and holds the
record the firmware reads. The NVS reader here is written apart from the tool's writer;
tools/nvs-host-check.sh also opens the image with the NVS implementation of the pinned ESP-IDF."""
import importlib.util
import json
import os
import re
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / 'tools/dev-enrollment.py'
spec = importlib.util.spec_from_file_location('dev_enrollment', TOOL)
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)
storage_layout = tool.storage_layout

# Synthetic values: no unit has them.
IDENTITY = {'device_mac': '02:00:00:12:34:56', 'did': 4000000001, 'lan_token': '00112233445566778899aabbccddeeff',
            'account_uid': 6000000002}
TABLE = storage_layout.parse_csv((ROOT / 'partitions-stock.csv').read_text())


def read_nvs(image):
    """{namespace: {key: value}} of a version 2 NVS image, checking every CRC on the way."""
    crc = lambda data: zlib.crc32(data, 0xFFFFFFFF) & 0xFFFFFFFF  # noqa: E731
    names, values, chunks = {}, {}, {}
    for start in range(0, len(image), 4096):
        page = image[start:start + 4096]
        if page == b'\xff' * 4096:
            continue
        state, sequence, version = struct.unpack_from('<IIB', page)
        assert state == 0xFFFFFFFE and version == 0xFE and sequence == 0, 'one active page'
        assert struct.unpack_from('<I', page, 28)[0] == crc(page[4:28]), 'page header CRC'
        states = [(page[32 + i // 4] >> (i % 4 * 2)) & 3 for i in range(126)]
        index = 0
        while index < 126 and states[index] != 3:
            assert states[index] == 2, 'entry is written'
            entry = page[64 + index * 32:96 + index * 32]
            namespace, kind, span, chunk, stored = struct.unpack_from('<BBBBI', entry)
            assert stored == crc(entry[:4] + entry[8:]), 'entry CRC'
            key = entry[8:24].split(b'\0')[0].decode()
            data = entry[24:]
            if namespace == 0:
                assert kind == 0x01 and span == 1
                names[data[0]] = key
            elif kind in (0x01, 0x02, 0x08):
                assert span == 1 and chunk == 0xFF and data[kind & 0xF:] == b'\xff' * (8 - (kind & 0xF))
                values[(namespace, key)] = int.from_bytes(data[:kind & 0xF], 'little')
            elif kind == 0x42:
                size, reserved, data_crc = struct.unpack('<HHI', data)
                assert span == 1 + -(-size // 32) and chunk == 0 and reserved == 0xFFFF
                assert all(state == 2 for state in states[index:index + span])
                body = page[96 + index * 32:96 + (index + span - 1) * 32]
                assert crc(body[:size]) == data_crc and body[size:] == b'\xff' * (len(body) - size)
                chunks[(namespace, key)] = body[:size]
            else:
                assert kind == 0x48 and span == 1 and chunk == 0xFF
                size, count, first, reserved = struct.unpack('<IBBH', data)
                assert (count, first, reserved) == (1, 0, 0xFFFF) and len(chunks[(namespace, key)]) == size
                values[(namespace, key)] = chunks.pop((namespace, key))
            index += span
        assert page[64 + index * 32:] == b'\xff' * (4096 - 64 - index * 32), 'nothing after the record'
    assert not chunks, 'every blob has its index'
    result = {name: {} for name in names.values()}
    for (namespace, key), value in values.items():
        result[names[namespace]][key] = value
    return result


class DevEnrollmentTest(unittest.TestCase):
    def test_the_image_is_the_device_record_range_with_the_record(self):
        image, found = tool.build(IDENTITY)
        self.assertEqual((found.name, found.offset, found.size), ('devrec', 0x3F3000, 0x5000))
        self.assertEqual(len(image), 0x5000)
        self.assertEqual(read_nvs(image), {'xiaomi': {
            'did': 4000000001, 'lan_token': bytes.fromhex('00112233445566778899aabbccddeeff'),
            'mac': bytes.fromhex('020000123456')}})
        # The firmware takes the range for NVS, and does not erase it, when a page starts like this.
        self.assertEqual(image[:4], b'\xfe\xff\xff\xff')
        self.assertEqual(image[0x1000:], b'\xff' * 0x4000)
        # The entries the sizing model counts for this record (tools/nvs_sizing.py): ten with
        # the Cloud fields and a region, and the namespace.
        cloud, _ = tool.build(IDENTITY, enable_cloud=True)
        self.assertEqual(read_nvs(cloud)['xiaomi'], {
            'did': 4000000001, 'lan_token': bytes.fromhex('00112233445566778899aabbccddeeff'),
            'mac': bytes.fromhex('020000123456'), 'cloud_enabled': 1, 'account_uid': 6000000002})
        self.assertEqual(len(tool.record_entries(*tool.parse_identity(IDENTITY, True))), 9 + 1)
        american = dict(IDENTITY, cloud_region='us')
        regional, _ = tool.build(american, enable_cloud=True)
        self.assertEqual(read_nvs(regional)['xiaomi'], dict(read_nvs(cloud)['xiaomi'], region=0x7375))
        self.assertEqual(len(tool.record_entries(*tool.parse_identity(american, True))), 10 + 1)
        # The keys are the ones the firmware asks for.
        sources = (ROOT / 'main/miio_lan.cpp').read_text() + (ROOT / 'main/wifi_broker_platform.cpp').read_text()
        for key in read_nvs(regional)['xiaomi']:
            self.assertIn(f'"{key}"', sources)
        self.assertIn(f'"{tool.NAMESPACE}"', sources)

    @unittest.skipUnless(os.environ.get('NVS_IMAGE_READ'), 'needs tools/nvs-host-check.sh (the pinned ESP-IDF)')
    def test_the_nvs_library_of_the_sdk_reads_the_image(self):
        for enable_cloud, region in ((False, None), (True, None), (True, 'sg')):
            image, _ = tool.build(dict(IDENTITY, cloud_region=region), enable_cloud)
            with tempfile.TemporaryDirectory() as directory:
                path = Path(directory) / 'record.bin'
                path.write_bytes(image)
                read = json.loads(subprocess.run([os.environ['NVS_IMAGE_READ'], str(path)], check=True,
                                                 capture_output=True, text=True).stdout)
            expected = {'did': 4000000001, 'lan_token': '00112233445566778899aabbccddeeff', 'mac': '020000123456',
                        'used_entries': 8, 'namespaces': 1, 'usable': True}
            if enable_cloud:
                expected.update(cloud_enabled=1, account_uid=6000000002, used_entries=10)
            if region:
                expected.update(region=region, used_entries=11)
            self.assertEqual(read, expected)

    def test_the_regions_are_the_ones_the_firmware_serves(self):
        header = (ROOT / 'main/deployment_region.h').read_text()
        table = header[header.index('Table[] = {'):header.index('};', header.index('Table[] = {'))]
        pairs = re.findall(r"\{\{\{'(.)', '(.)'\}\}, \{\{'(.)', '(.)'\}\}\}", table)
        self.assertEqual(tuple(a + b for a, b, _, _ in pairs), tool.REGIONS)
        self.assertEqual(len(pairs), table.count("{{{'"))
        # Without a region the record has no such key, and the firmware takes the first entry.
        self.assertNotIn('region', read_nvs(tool.build(IDENTITY, enable_cloud=True)[0])['xiaomi'])
        for region in tool.REGIONS:
            stored = read_nvs(tool.build(dict(IDENTITY, cloud_region=region))[0])['xiaomi']['region']
            self.assertEqual(stored.to_bytes(2, 'little').decode(), region)

    def test_the_command_writes_that_range_and_only_it(self):
        image, found = tool.build(IDENTITY)
        command = tool.flash_command(image, found, 'record.bin')
        self.assertEqual(command, 'esptool.py --chip esp32 --port "$PORT" write_flash 0x3f3000 record.bin')
        minvs = storage_layout.find(TABLE, 'minvs')
        self.assertEqual(found.offset + len(image), minvs.offset)
        for partition in TABLE:
            self.assertFalse(found.offset < partition.offset + partition.size and partition.offset < found.offset + len(image),
                             partition.name)
        # An image of another size, or for another place, gets no command.
        Partition = storage_layout.Partition
        for bad_image, bad_range in ((image + b'\xff' * 0x1000, found), (image[:0x4000], found), (image + b'\xff', found),
                                     (image, Partition('devrec', 1, 2, 0x3F4000, 0x5000)),
                                     (image, Partition('minvs', 1, 0xFE, 0x3F8000, 0x4000)),
                                     (image, Partition('devrec', 1, 2, 0x3F3000, 0x9000))):
            with self.assertRaises(ValueError):
                tool.flash_command(bad_image, bad_range, 'record.bin')

    def test_a_table_without_that_range_gets_no_image(self):
        def table(**changes):
            return tuple(partition._replace(**changes[partition.name]) if partition.name in changes else partition
                         for partition in TABLE)
        tables = (
            table(minvs={'offset': 0x3F3000, 'size': 0x9000}),      # the protected partition takes the gap
            table(coredump={'size': 0x15000}),                      # the gap is gone
            tuple(partition for partition in TABLE if partition.name != 'minvs'),
            TABLE + (storage_layout.Partition('devrec', 1, 2, 0x3F3000, 0x5000),),  # a table entry of that name
        )
        for number, changed in enumerate(tables):
            with self.assertRaises(ValueError, msg=number):
                tool.build(IDENTITY, table=changed)
        # A layout that puts the record into a table partition, or into the protected one.
        layout = storage_layout.LAYOUT
        for label in ('nvs', 'minvs', 'coredump'):
            moved = layout._replace(places={**layout.places, 'xiaomi': label})
            with self.assertRaises(ValueError, msg=label):
                tool.build(IDENTITY, layout=moved)
        # A range that would reach into the protected partition is refused by name.
        reaching = layout._replace(external=(storage_layout.External('devrec', 1, 2, after='coredump', before='minvs'),),
                                   never_written=('minvs', 'devrec'))
        with self.assertRaises(ValueError):
            tool.build(IDENTITY, layout=reaching)

    def test_identities_that_are_refused(self):
        def changed(**fields):
            return {**IDENTITY, **fields}
        missing = dict(IDENTITY)
        del missing['did']
        for identity in (missing, [], 'text', changed(did=0), changed(did=2 ** 64), changed(did='1'), changed(did=True),
                         changed(lan_token='00' * 16), changed(lan_token='ff' * 16), changed(lan_token='0011'),
                         changed(lan_token='zz' * 16), changed(lan_token=5), changed(device_mac='020000123456'),
                         changed(device_mac='03:00:00:12:34:56'), changed(device_mac='00:00:00:00:00:00'),
                         changed(device_mac=None)):
            with self.assertRaises(ValueError, msg=identity):
                tool.build(identity)
        for region in ('cn', 'DE', 'd', 'deu', '', 0, ['de']):
            with self.assertRaises(ValueError, msg=region):
                tool.build(changed(cloud_region=region))
        for uid in (None, 0, '6000000002', 2 ** 64):
            with self.assertRaises(ValueError, msg=uid):
                tool.build(changed(account_uid=uid), enable_cloud=True)
        # Without the Cloud client the account id is not written, whatever it is.
        image, _ = tool.build(changed(account_uid='anything'))
        self.assertNotIn('account_uid', read_nvs(image)['xiaomi'])

    def test_command_line(self):
        with tempfile.TemporaryDirectory() as directory:
            identity, out = Path(directory) / 'identity.json', Path(directory) / 'record.bin'
            identity.write_text(json.dumps(IDENTITY))
            done = subprocess.run([sys.executable, str(TOOL), '--identity', str(identity), '--out', str(out)],
                                  capture_output=True, text=True)
            self.assertEqual(done.returncode, 0, done.stderr)
            self.assertIn(f'esptool.py --chip esp32 --port "$PORT" write_flash 0x3f3000 {out}', done.stdout)
            self.assertEqual(done.stdout.count('esptool.py'), 1)
            self.assertEqual(out.stat().st_size, 0x5000)
            self.assertEqual(out.stat().st_mode & 0o777, 0o600)
            # Neither the token nor the device id is printed.
            self.assertNotIn(IDENTITY['lan_token'], done.stdout + done.stderr)
            self.assertNotIn(str(IDENTITY['did']), done.stdout + done.stderr)
            # An existing file is not replaced, and a refused identity leaves no file.
            again = subprocess.run([sys.executable, str(TOOL), '--identity', str(identity), '--out', str(out)],
                                   capture_output=True, text=True)
            self.assertNotEqual(again.returncode, 0)
            identity.write_text(json.dumps({**IDENTITY, 'did': 0}))
            other = Path(directory) / 'other.bin'
            refused = subprocess.run([sys.executable, str(TOOL), '--identity', str(identity), '--out', str(other)],
                                     capture_output=True, text=True)
            self.assertNotEqual(refused.returncode, 0)
            self.assertFalse(other.exists())
            # No option names an offset, a size or a partition.
            usage = subprocess.run([sys.executable, str(TOOL), '--help'], capture_output=True, text=True).stdout
            for forbidden in ('--offset', '--size', '--partition', '--address'):
                self.assertNotIn(forbidden, usage)


if __name__ == '__main__':
    unittest.main()
