"""Host-only checks of BLE payloads and owner startup verdicts."""

import unittest

from sim.rvc import owner_ble, owner_boot


class OwnerBootTests(unittest.TestCase):
    boot = (
        b"RVC-B9 MJSTG1 reset=1\r\n"
        b"D (12) rvc: RVC-B9 matter_ep1 t_ms=10 heap=2 min=1 largest=1\r\n"
    )
    saved = boot + b"RVC-B9 got_ipv4\r\n"
    steps = [
        b"RVC-B9 ble_advertising=1\r\n",
        b"\x1b[0;32mI (13) rvc: SoftAP owner accepted\x1b[0m\r\n",
        b"SoftAP open configured\r\n",
        b"SoftAP station joined\r\n",
        b"SoftAP UDP ready\r\n",
    ]
    empty = boot + b"".join(steps)
    hci = ["service=1 name=1"]

    def test_service_requires_a_complete_ad_structure(self):
        data = b"\x02\x01\x06\x0b\x16\xf6\xff" + bytes(8)
        service = owner_ble.matter_service
        self.assertTrue(service(data))
        self.assertFalse(service(data[:-1]))
        self.assertFalse(service(data.replace(b"\x16", b"\xff")))
        self.assertFalse(service(data.replace(b"\xf6\xff", b"\xff\xf6")))

    def test_scan_response_requires_the_complete_name(self):
        data = b"\x0b\x16\xf6\xff" + bytes(8)
        name = b"Mi Robot Vacuum-Mop Essential"
        for response, valid in (
            (b"\x1e\x09" + name, 1),
            (b"\x1e\x08" + name, 0),
            (b"\x09\x09Mi Robot", 0),
            (b"", 0),
        ):
            self.assertEqual(
                owner_ble.advertising_verdict(data, response), f"service=1 name={valid}"
            )

    def test_advertisement_and_name_must_both_be_active(self):
        for hci in (
            [],
            ["service=1 name=0"],
            ["service=0 name=1"],
            ["service=1 name=0", *self.hci],
        ):
            self.assertFalse(owner_boot.checks(self.empty, hci, False)["hci"])

    def test_unowned_requires_ble_and_dhcp_in_one_boot(self):
        self.assertTrue(all(owner_boot.checks(self.empty, self.hci, False).values()))
        for step in self.steps:
            rows = self.empty.replace(step, b"")
            self.assertFalse(all(owner_boot.checks(rows, self.hci, False).values()))
        for extra in (
            self.boot,
            b"RVC-B9 got_ipv4\n",
            b"RVC-B9 sta_connected=1\n",
            b"SoftAP committed\n",
            b"Guru Meditation Error\n",
        ):
            self.assertFalse(
                all(owner_boot.checks(self.empty + extra, self.hci, False).values())
            )

    def test_saved_station_never_enables_ap(self):
        self.assertTrue(all(owner_boot.checks(self.saved, [], True).values()))
        self.assertFalse(owner_boot.checks(self.boot, [], True)["station"])
        self.assertFalse(
            owner_boot.checks(self.saved + self.steps[1], [], True)["softap_closed"]
        )


if __name__ == "__main__":
    unittest.main()
