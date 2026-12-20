"""Independent contract checks for the simulated MCU and discovery validator."""

import struct
import unittest

from sim.e2e.emu import discovery
from sim.purifiers.peer import Peer, PRODUCTS, application_name, startup


class PurifierPeerTests(unittest.TestCase):
    def test_candidate_projects(self):
        self.assertEqual(application_name("mb3", "sim"), "airpurifier_3h_matter")
        for selector in ("meb1", "mb5", "vb4", "za1"):
            with self.subTest(selector=selector):
                self.assertEqual(
                    application_name(selector, "candidate"), f"airpurifier_{selector}_matter"
                )
                self.assertEqual(application_name(selector, "sim"), f"airpurifier_{selector}_sim")

    def test_startup_order(self):
        for profile in PRODUCTS:
            peer = Peer(profile)
            lines = []
            while peer.start:
                lines.append(peer.tick(0).decode().rstrip("\r"))
                self.assertEqual(peer.tick(5), b"")
                self.assertEqual(peer.feed(b"o", 10), b"")
                self.assertEqual(peer.feed(b"k\r", 15), b"")
            self.assertEqual(len(lines), peer.announced)
            self.assertEqual(lines, startup(profile))
            self.assertTrue(peer.tick(25).startswith(b"properties_changed "))
            if profile == "meb1":
                self.assertEqual(lines.pop(0), "echo off")
            self.assertEqual(lines.pop(0), f"model {peer.product.model}")
            if profile == "za1":
                self.assertEqual(lines, ["mcu_version 0900"])
            else:
                index = 0 if profile == "mb3" else 1
                self.assertEqual(
                    lines.pop(index), f"ble_config set {peer.product.ble} 0900"
                )
                self.assertEqual(lines, ["mcu_version 0900"])

    def test_native_addresses_and_types(self):
        for profile in PRODUCTS:
            peer = Peer(profile)
            result = peer.command("down get_properties 2 1 2 2")
            if profile == "mb3":
                self.assertEqual(result, "result 2 1 0 0 2 2 0 false")
            else:
                self.assertEqual(result, "result 2 1 0 false 2 2 0 0")
            if profile in ("meb1", "mb5", "vb4"):
                result = peer.command("down get_properties 3 1 3 4 3 7 4 1 4 3")
                self.assertEqual(
                    result, "result 3 1 0 47 3 4 0 23 3 7 0 22.5 4 1 -4004 4 3 -4004"
                )
            if profile != "mb3":
                self.assertNotEqual(
                    peer.command("down set_properties 2 1 1"), "result 2 1 0"
                )
                self.assertFalse(peer.values[peer.power])

    def test_favorite_limits_and_aliases(self):
        for profile, (s, p), limit in (
            ("meb1", (14, 1), 14),
            ("mb5", (9, 5), 11),
            ("vb4", (9, 5), 11),
            ("za1", (10, 10), 14),
            ("mb3", (10, 10), 14),
        ):
            peer = Peer(profile)
            prefix = f"down set_properties {s} {p} "
            self.assertEqual(peer.command(prefix + str(limit)), f"result {s} {p} 0")
            self.assertEqual(
                peer.command(prefix + str(limit + 1)), f"result {s} {p} -4005"
            )
            self.assertEqual(peer.values[s, p], limit)
        peer = Peer("vb4")
        self.assertEqual(
            peer.command("down set_properties 15 1 8 9 9 2"), "result 15 1 0 9 9 0"
        )
        self.assertEqual(
            peer.command("down get_properties 9 5 2 5"), "result 9 5 0 8 2 5 0 2"
        )

    def test_smartmi_no_manual_or_favorite_report(self):
        peer = Peer("za1")
        self.assertEqual(peer.command("down set_properties 2 5 3"), "result 2 5 -4005")
        self.assertEqual(peer.command("down action 8 1"), "result 8 1 -4003")
        self.assertNotIn(" 10 10 ", peer.report())
        self.assertEqual(peer.command("down get_properties 10 10"), "result 10 10 0 4")

    def test_poll_serialization(self):
        peer = Peer("mb5")
        peer.start.clear()
        peer.dirty = False
        self.assertEqual(peer.tick(0), b"get_down\r")
        self.assertEqual(peer.feed(b"down get_pro", 25), b"")
        self.assertEqual(peer.feed(b"perties 2 1\r", 50), b"result 2 1 0 false\r")
        self.assertEqual(peer.tick(225), b"")
        peer.feed(b"ok\r", 250)
        self.assertEqual(peer.tick(250), b"get_down\r")
        with self.assertRaises(TimeoutError):
            peer.tick(1251)

    def test_no_hidden_update_or_mismatched_address(self):
        peer = Peer("meb1")
        for command in (
            "down update_fw",
            "down get_properties 10 10",
            "down set_properties 2 1",
        ):
            with self.assertRaises(ValueError):
                peer.command(command)

    def test_identity_matches_across_transports(self):
        adv = b"\x0b\x16\xf6\xff\0" + struct.pack("<H", 23) + bytes(5)
        for profile, product in PRODUCTS.items():
            name = (product.name + "-0023").encode("ascii")
            response = bytes((len(name) + 1, 9)) + name
            self.assertLessEqual(len(response), 31)
            ble = discovery.ble_verdict(adv, response, False, product.name)
            txt = {b"DN": name, b"D": b"23", b"DT": b"45", b"CM": b"1"}
            self.assertTrue(
                all(discovery.verdict([ble], [txt], False, product.name).values())
            )
            if profile != "mb3":
                self.assertFalse(discovery.ble_verdict(adv, response, False)[1])
                self.assertFalse(discovery.verdict([ble], [txt], False)["DN"])
