"""The synthetic OTA boot exercise consumes the exact wrapped ESP image."""

import struct
import unittest

from sim.purifiers.packages import common_application


class PackageTests(unittest.TestCase):
    def setUp(self):
        self.payload = b"123456789"
        self.matter = (
            struct.pack("<IQI", 0x1BEEF11E, 18 + len(self.payload), 2)
            + b"\x15\x18"
            + self.payload
        )
        self.xiaomi = self.payload + struct.pack("<I", 0x2DFD2D88)

    def test_shared_payload_and_xiaomi_crc(self):
        self.assertEqual(
            common_application(self.matter, self.xiaomi, self.payload), self.payload
        )

    def test_different_payloads_and_wrong_checksum(self):
        for matter, xiaomi, payload in (
            (self.matter, self.xiaomi, self.payload[:-1]),
            (self.matter, self.xiaomi[:-1] + b"\0", self.payload),
            (self.matter, b"0" + self.xiaomi[1:], self.payload),
            (self.matter[:-1] + b"0", self.xiaomi, self.payload),
            (self.matter[:-1], self.xiaomi, self.payload),
            (b"", self.xiaomi, self.payload),
        ):
            with self.subTest(matter=matter, xiaomi=xiaomi), self.assertRaises(ValueError):
                common_application(matter, xiaomi, payload)
