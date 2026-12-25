"""tools/rename-image.py: the image for all five purifiers under an older name."""
import hashlib
import importlib.util
from pathlib import Path
import struct
import sys
import unittest

TOOLS = Path(__file__).resolve().parents[1] / 'tools'
sys.path.insert(0, str(TOOLS))
spec = importlib.util.spec_from_file_location('rename_image', TOOLS / 'rename-image.py')
rename_image = importlib.util.module_from_spec(spec)
spec.loader.exec_module(rename_image)


def image(name=b'airpurifier_matter'):
    descriptor = struct.pack('<I', 0xABCD5432) + bytes(12) + b'0.9.4'.ljust(32, b'\0') + name.ljust(32, b'\0')
    first = descriptor.ljust(300, b'\x5a')
    second = bytes(range(64))
    app = bytearray(b'\xe9\x02'.ljust(23, b'\0') + b'\x01')
    checksum = 0xEF
    for data in (first, second):
        app += struct.pack('<II', 0x3F400020, len(data)) + data
        for byte in data:
            checksum ^= byte
    app += bytes(15 - len(app) % 16) + bytes([checksum])
    app += hashlib.sha256(app).digest()
    return bytes(app) + bytes(68)


class RenameTest(unittest.TestCase):
    def test_only_the_name_and_the_checks_change(self):
        app = image()
        new = rename_image.rename(app, 'airpurifier_vb4_matter') + bytes(68)
        self.assertEqual(rename_image.app_descriptor(new), ('airpurifier_vb4_matter', '0.9.4'))
        self.assertEqual(new, image(b'airpurifier_vb4_matter'))

    def test_refused(self):
        for app, name in ((image(), 'airpurifier_matter'), (image(), 'robot_rvc_matter'),
                          (image(b'airpurifier_vb4_matter'), 'airpurifier_vb4_matter'),
                          (image()[:200] + b'x' + image()[201:], 'airpurifier_vb4_matter')):
            with self.assertRaises(ValueError):
                rename_image.rename(app, name)

    def test_container(self):
        app = image()
        header = struct.pack('<IQI', rename_image.MAGIC, 0, 40) + b'tlv' + hashlib.sha256(app).digest()
        signed = app[:-1] + b'\1'
        self.assertEqual(rename_image.wrap(header + app, app, signed),
                         header.replace(hashlib.sha256(app).digest(), hashlib.sha256(signed).digest()) + signed)
        with self.assertRaises(ValueError):
            rename_image.wrap(header[:-1] + b'x' + app, app, signed)


if __name__ == '__main__':
    unittest.main()
