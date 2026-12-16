"""Tests of the portable fixture and result checks. No simulator is started."""

import hashlib
import struct
import unittest
import zlib

from sim.rvc.amicro import Amicro
from sim.rvc.run import (
    BATCHES, CHANGES, J1_AP, ap_nvs, console_messages, diagnostics, j1_frame, j1_verdict, verdict
)


class TestScenario(unittest.TestCase):
    def test_ap_fixture(self):
        # esp_idf_nvs_partition_gen 0.1.9, v2, 0x4000 bytes, two CSV entries:
        # nvs.net80211,namespace,,
        # opmode,data,u8,2
        expected = "5cb615c050bcbf08754da8d41648a5d270fcad32660e7590009de77a3b7d3fef"
        self.assertEqual(hashlib.sha256(ap_nvs()).hexdigest(), expected)

    def test_console_allowlist(self):
        console = (
            b"raw boot message\nRVC-B4 station_empty\nRVC-B5 uart_ready\n"
            b"RVC-B5 unrelated_text\nRVC-B5 station_empty extra_data\n"
            b"esp_wifi_start() failed\ntask_wdt: Task watchdog got triggered.\n"
        )
        rows, bad = diagnostics(console)
        self.assertEqual(rows, ["RVC-B4 station_empty", "RVC-B5 uart_ready"])
        self.assertEqual(bad, ["esp_wifi_start failed", "task_wdt triggered"])

    def test_idf_prefixes_colors_and_reset(self):
        console = (
            b"RVC-B4 station_empty\n"
            b"D (9) rvc: RVC-B9 uart_ready\x1b[0m\r\n"
            b"\x1b[0;32mI (13) rvc: RVC-B9 got_ipv4\x1b[0m\r\n"
            b"\x1b[0;33mW (20) robot_link: RVC-B9 station_empty extra_data\x1b[0m\r\n"
            b"\x1b[0;31mE (25) miot_uart: RVC-B9 uart1_failed\x1b[0m\r\n"
            b"I (42) rvc: RVC-MEM ble_off=1 internal=123 internal_min=45 largest=34\x1b[0m\n"
            b"\x1b[32mI (50) rvc: RVC-UART rx=3 tx=3 polls=2 fifo=0 full=0 parity=0 frame=0 break=0\x1b[0m\n"
            b"\x1b[0;32mI (55) rvc: RVC-LAB ap_started\x1b[0m\r\n"
            b"unrelated I (60) rvc: RVC-B9 uart_ready\n"
        )
        rows, bad = diagnostics(console)
        self.assertEqual(rows, ["RVC-B4 station_empty", "RVC-B9 uart_ready", "RVC-B9 got_ipv4"])
        self.assertEqual(bad, ["uart1_failed"])
        self.assertEqual(
            console_messages(console).splitlines()[3:8],
            [
                b"RVC-B9 station_empty extra_data",
                b"RVC-B9 uart1_failed",
                b"RVC-MEM ble_off=1 internal=123 internal_min=45 largest=34",
                b"RVC-UART rx=3 tx=3 polls=2 fifo=0 full=0 parity=0 frame=0 break=0",
                b"RVC-LAB ap_started",
            ],
        )

    def setUp(self):
        self.peer = Amicro()
        self.peer.gets, self.peer.reports, self.peer.acks = 20, 7, 27
        self.timeline = [(1, 0, 84), *CHANGES.values()]
        self.frames = set(BATCHES)

    def evaluate(self, variant, report_as=None, failure=False):
        prefix = f"RVC-{report_as or variant} "
        rows = [
            prefix + line
            for line in [
                "MJSTG1 reset=1",
                "uart_ready",
                "station_empty",
                "wifi_sta t_ms=10 heap=123 min=100 largest=90",
                "matter_ep1 t_ms=960 heap=120 min=100 largest=90",
                "tick t_ms=1020 heap=120 min=100 largest=90",
                "stack_min robot=2000 miot_ascii=3000 CHIP=4000 wifi=5000",
                "miot have=0xff queue=0 readback=1 abandoned=0 rx_err=0",
            ]
        ]
        raw = "\n".join(rows).encode()
        if failure:
            raw += b"\nRVC-B5 matter_start_failed\n"
        return verdict(variant, self.peer, self.frames, self.timeline, *diagnostics(raw))

    def test_broker_profiles(self):
        sample = " t_ms=10 heap=123 min=100 largest=90"
        entries = [
            "MJSTG1 reset=1", "entry" + sample, "storage" + sample, "uart1" + sample,
            "matter_ep1" + sample, "tick" + sample,
            "stack_min robot=2000 miot_ascii=3000 CHIP=4000 wifi=5000",
            "miot have=0xff queue=0 readback=1 abandoned=0 rx_err=0",
        ]

        def evaluate(extra, broker=True):
            raw = "\n".join("RVC-B9 " + row for row in entries + extra).encode()
            return verdict("B9", self.peer, self.frames, self.timeline, *diagnostics(raw), broker=broker)

        self.assertTrue(all(evaluate([]).values()))
        entries[-1] = "miot have=0xff queue=1 readback=1 abandoned=0 rx_err=0"
        self.assertTrue(all(evaluate([]).values()))
        entries[-1] = "miot have=0xff queue=2 readback=1 abandoned=0 rx_err=0"
        self.assertFalse(evaluate([])["diagnostics"])
        entries[-1] = "miot have=0xff queue=0 readback=1 abandoned=0 rx_err=0"
        self.assertFalse(evaluate([], broker=False)["diagnostics"])
        self.assertFalse(evaluate(["uart_ready"])["profile"])
        self.assertFalse(evaluate(["factory_failed"])["one_boot"])

    def test_build_selection(self):
        self.assertTrue(all(self.evaluate("B4").values()))
        self.assertTrue(all(self.evaluate("B5").values()))
        self.assertTrue(all(self.evaluate("B6").values()))
        self.assertTrue(all(self.evaluate("B7").values()))
        self.assertTrue(all(self.evaluate("B8").values()))
        self.assertTrue(all(self.evaluate("B9").values()))
        self.assertFalse(all(self.evaluate("B4", "B5").values()))
        self.assertFalse(self.evaluate("B5", failure=True)["one_boot"])

    def test_missing_ack_or_error(self):
        self.peer.acks -= 1
        self.assertFalse(self.evaluate("B4")["acks"])
        self.peer.acks += 1
        self.frames.add("ESP > error")
        self.assertFalse(self.evaluate("B4")["acks"])

    def test_missing_poll_or_state(self):
        self.frames.pop()
        self.timeline.pop()
        result = self.evaluate("B5")
        self.assertFalse(result["batches"])
        self.assertFalse(result["telemetry"])

    def test_unexpected_command(self):
        self.peer.feed(b"down action 2 1\r", 0)
        self.assertFalse(self.evaluate("B5")["no_commands"])

    def test_purifier_requests_do_not_belong_to_robot(self):
        for frame in (b"down MIIO_mcu_version_req", b"down set_properties 13 9 60"):
            with self.subTest(frame=frame):
                self.peer = Amicro()
                self.peer.feed(frame + b"\r", 0)
                self.assertFalse(self.evaluate("B7")["no_commands"])


class J1Tests(unittest.TestCase):
    def test_injection_round_trip(self):
        text = j1_frame()
        self.assertTrue(text.isprintable())
        self.assertNotIn("\\", text)
        b = text.encode("ascii")
        self.assertEqual(b[0:4], b"RVC4")
        self.assertEqual((b[4], b[5]), (32, 32))
        self.assertEqual(b[6:38], J1_AP["ssid"].encode("ascii"))
        self.assertEqual(b[38:-4], J1_AP["password"].encode("ascii"))
        self.assertEqual(struct.unpack("<I", b[-4:])[0], zlib.crc32(b[:-4]))
        self.assertEqual(diagnostics(b + b"\n"), ([], []))

    def test_address_callbacks_in_either_order(self):
        for events in (
            ["sta_connected=1", "dnssd_window=1", "got_ipv4"],
            ["got_ipv6", "dnssd_window=1", "sta_connected=1"],
        ):
            frame = "\n".join(f"RVC-B9 {s}" for s in ("uart_ready", "uart_accepted", *events))
            rows, errors = diagnostics(frame.encode())
            self.assertFalse(errors)
            self.assertTrue(all(j1_verdict("B9", rows).values()))

    def test_rejection_missing_window_or_unexpected_commit(self):
        rows = ["RVC-B9 uart_ready", "RVC-B9 uart_rejected", "RVC-B8 dnssd_window=1"]
        checks = j1_verdict("B9", rows)
        self.assertFalse(checks["j1"])
        self.assertFalse(checks["window"])
        self.assertFalse(checks["station"])
        for event in ("station_saved=1", "fabric_committed", "commissioning_complete"):
            self.assertFalse(j1_verdict("B9", rows + ["RVC-B9 " + event])["uncommissioned"])
