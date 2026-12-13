"""Synthetic Bluetooth and DNS-SD packets, without Bumble, sockets or a board."""

import struct
import unittest

from sim.e2e.emu import discovery as probe


def service_data(disc):
    # Flags followed by the service data AD element, advertising version 1.
    return (
        b"\x02\x01\x06\x0b\x16\xf6\xff\0" + struct.pack("<H", disc | 0x1000) + bytes(5)
    )


def scan_response(name, kind=9):
    return bytes((len(name) + 1, kind)) + name


def reply(service=b"\x08_matterc\x04_udp", ttl=120, owner=None):
    query = service + b"\x05local\0" + struct.pack("!HH", 12, 1)
    ptr = b"\xc0\x0c" + struct.pack("!HHIH", 12, 1, ttl, 7)
    instance = b"\x04unit\xc0\x0c"
    owner = owner or struct.pack("!H", 0xC000 | (12 + len(query) + len(ptr)))
    txt = b"".join(
        bytes([len(field)]) + field
        for field in (b"D=23", b"CM=1", b"DN=Mi Air Purifier 3H-0023", b"DT=45")
    )
    return (
        struct.pack("!6H", 0x1674, 0x8400, 1, 1, 0, 1)
        + query
        + ptr
        + instance
        + owner
        + struct.pack("!HHIH", 16, 0x8001, 120, len(txt))
        + txt
    )


class DiscoveryTests(unittest.TestCase):
    def test_complete_ble_name_and_service_data(self):
        adv = service_data(23)
        name = b"Mi Air Purifier 3H-0023"
        self.assertEqual(probe.ble_verdict(adv, scan_response(name), False), (23, True))
        for bad in (
            scan_response(name, 8),
            scan_response(name[:-1]),
            scan_response(b"Mi 3H-0023"),
        ):
            self.assertEqual(probe.ble_verdict(adv, bad, False), (23, False))
        for bad in (adv[:-1], adv.replace(b"\xf6\xff", b"\xff\xf6"), b""):
            self.assertEqual(
                probe.ble_verdict(bad, scan_response(name), False), (None, False)
            )

    def test_robot_retains_its_name_and_type(self):
        name = b"Mi Robot Vacuum-Mop Essential"
        data = probe.ble_verdict(service_data(4095), scan_response(name), True)
        txt = {b"D": b"4095", b"CM": b"1", b"DN": name, b"DT": b"116"}
        self.assertTrue(all(probe.verdict([data], [txt], True).values()))

    def test_active_commissionable_ptr_owns_the_txt(self):
        records = probe.commissionable_txt(reply())
        self.assertEqual(len(records), 1)
        self.assertTrue(all(probe.verdict([(23, True)], records, False).values()))
        self.assertEqual(probe.commissionable_txt(reply(ttl=0)), [])
        self.assertEqual(probe.commissionable_txt(reply(owner=b"\x03alt\xc0\x0c")), [])
        self.assertEqual(
            probe.commissionable_txt(reply(service=b"\x07_matter\x04_tcp")), []
        )
        for field, value in (
            (b"D", b"24"),
            (b"DN", b"Mi Air Purifier 3H"),
            (b"DT", b"0"),
            (b"CM", b"0"),
        ):
            txt = {**records[0], field: value}
            self.assertFalse(all(probe.verdict([(23, True)], [txt], False).values()))
        for invalid in ([], [(23, False)], [(23, True), (24, True)]):
            self.assertFalse(all(probe.verdict(invalid, records, False).values()))

    def test_bad_name_pointer_or_truncated_txt(self):
        with self.assertRaises(ValueError):
            probe.dns_name(b"\xc0\x00", 0)
        with self.assertRaises(ValueError):
            probe.commissionable_txt(reply()[:-1])


if __name__ == "__main__":
    unittest.main()
