"""Replay synthetic Amicro frames through the C planner and shared UART transport."""

import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest

from sim.rvc.amicro import Amicro

HERE = Path(__file__).resolve().parent
SRC = HERE.parents[1]


class RobotLinkTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        work = Path(temp.name)
        cls.exe = work / "rvc"
        (work / "esp_log.h").write_text(
            "#include <stdio.h>\n"
            "#define ESP_LOGI(tag, fmt, ...) do { (void)(tag); if (0) printf(fmt, __VA_ARGS__); } while (0)\n"
            "#define ESP_LOGW ESP_LOGI\n"
            '#define LOG_FORMAT(level, fmt) #level " (%u) %s: " fmt "\\n"\n'
            "#define esp_log_timestamp() 0u\n"
            "#define esp_rom_printf(...) do { if (0) printf(__VA_ARGS__); } while (0)\n"
        )
        sources = [
            "robot/main/rvc_model.c",
            "robot/main/rvc_spec.c",
            "robot/main/robot_link.c",
            "main/miot_uart.c",
            "main/miot_protocol.c",
            "main/miot_lifecycle.c",
        ]
        subprocess.run(
            [
                *shlex.split(os.environ.get("CC", "cc")),
                "-std=c11",
                "-DMIOT_HOST_TEST",
                "-Wall",
                "-Wextra",
                "-Werror",
                *shlex.split(os.environ.get("CFLAGS", "")),
                "-DMIOT_PRODUCT_MJSTG1=1",
                "-I",
                work,
                "-I",
                SRC / "robot/main",
                "-I",
                SRC / "main",
                HERE / "host.c",
                *(SRC / s for s in sources),
                "-lm",
                "-o",
                cls.exe,
            ],
            cwd=work,
            env=dict(os.environ, TMPDIR=str(work), CLANG_MODULE_CACHE_PATH=str(work / "clang")),
            check=True,
        )

    def setUp(self):
        self.esp = subprocess.Popen(
            [self.exe],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            text=True,
            cwd=self.exe.parent,
        )
        self.mcu = Amicro(idle=True)
        self.wire = []
        self.mcu.trace = self.wire.append

    def tearDown(self):
        self.esp.stdin.close()
        self.esp.stdout.close()
        self.assertEqual(self.esp.wait(), 0)

    def cmd(self, ms, line):
        self.esp.stdin.write(f"{ms} {line}\n")
        self.esp.stdin.flush()
        out = self.esp.stdout.readline()
        self.assertTrue(out)
        return out.strip()

    def poll(self, ms):
        packet = self.mcu.tick(ms / 1000)
        self.assertEqual(packet, b"get_down\r")
        while packet:
            line = self.cmd(ms, packet[:-1].decode())
            packet = self.mcu.feed((line + "\r").encode(), ms / 1000)
        return self.cmd(ms, ":view")

    def test_robot_profile(self):
        self.assertEqual(self.cmd(0, "model"), "mijia.vacuum.v2")
        self.assertEqual(self.cmd(0, "get_down"), "down MIIO_net_change unprov")
        self.assertEqual(self.cmd(500, "get_down"), "down none")
        self.assertEqual(self.cmd(70000, "get_down"), "down none")

    def test_roundtrip(self):
        for ms, command, expected in [
            (0, ":settings", "op=0 run=2 clean=1 have=255 battery=150"),
            (500, ":state", "op=0"),
            (1000, ":max", "op=0 run=2 clean=3"),
            (1500, ":edge", "op=0 run=2 clean=3"),
            (2000, None, "op=1 run=1 clean=3"),
            (3000, ":pause", "op=2 run=1 clean=3"),
            (5000, ":resume", "op=1 run=1 clean=3"),
            (6000, ":home", "op=64 run=1 clean=3"),
            (18000, None, "op=65 run=2 clean=3 have=255 battery=150 completion=1 paused=2"),
            (19000, ":identify", "op=65 run=2 clean=3 have=255 battery=150 completion=0"),
        ]:
            if command:
                self.assertEqual(
                    self.cmd(ms, command), "queued 2" if command == ":edge" else "queued 1"
                )
            state = self.poll(ms)
            self.assertTrue(state.startswith(expected), (state, self.wire))
        self.assertEqual(self.mcu.identifies, 1)
        self.assertIn("ESP > down set_properties 2 4 3", self.wire)
        self.assertIn("ESP > down action 13 1", self.wire)
        self.assertIn("ESP > down action 6 1", self.wire)
        self.assertEqual((self.mcu.gets, self.mcu.sets, self.mcu.actions), (2, 2, 5))
        self.assertEqual(self.mcu.acks, 9 + self.mcu.reports)

    def test_rejected_edge_does_not_start(self):
        self.mcu.reject_mode = True
        self.poll(0)
        self.assertEqual(self.cmd(500, ":edge"), "queued 2")  # two steps in the plan
        self.assertEqual(self.cmd(500, ":depth"), "queue 1")  # only SET in the MIIO queue
        self.poll(500)
        self.assertIn("MCU > result 2 4 -4003", self.wire)
        self.assertEqual(self.cmd(500, ":depth"), "queue 0")
        for ms in (1000, 1500, 5500):
            self.assertIn("op=0 run=2", self.poll(ms))
        self.assertEqual(self.mcu.actions, 0)
        self.assertNotIn("ESP > down action 2 1", self.wire)
        self.mcu.reject_mode = False
        self.cmd(6000, ":edge")
        self.poll(6000)
        self.assertIn("op=1 run=1", self.poll(6500))
        self.assertEqual(self.mcu.actions, 1)

    def test_stop_before_get_down_preserves_reads(self):
        self.poll(0)
        self.cmd(100, ":settings")
        self.cmd(100, ":edge")
        self.cmd(100, ":state")
        self.assertEqual(self.cmd(110, ":depth"), "queue 3")
        self.cmd(150, ":idle")
        self.assertEqual(self.cmd(155, ":depth"), "queue 2")
        for ms in (500, 1000, 1500):
            self.poll(ms)
        self.assertEqual((self.mcu.gets, self.mcu.sets, self.mcu.actions), (2, 0, 0))

    def test_stop_with_set_in_flight(self):
        self.poll(0)
        self.cmd(200, ":edge")
        self.assertEqual(self.cmd(500, "get_down"), "down set_properties 2 4 3")
        self.cmd(505, ":idle")
        self.assertEqual(self.cmd(510, "result 2 4 0"), "ok")
        self.cmd(512, ":view")
        self.assertNotIn("action", self.cmd(1000, "get_down"))

    def test_stop_after_set_before_tick(self):
        self.poll(0)
        self.cmd(200, ":edge")
        self.assertEqual(self.cmd(500, "get_down"), "down set_properties 2 4 3")
        self.assertEqual(self.cmd(510, "result 2 4 0"), "ok")
        self.cmd(515, ":idle")
        self.cmd(520, ":view")
        self.assertNotIn("action", self.cmd(1000, "get_down"))

    def test_stop_after_success_before_action_dispatch(self):
        self.poll(0)
        self.cmd(200, ":edge")
        self.poll(500)
        self.assertEqual(self.cmd(505, ":depth"), "queue 1")
        self.cmd(510, ":idle")
        self.assertEqual(self.cmd(515, ":depth"), "queue 0")
        self.poll(1000)
        self.assertEqual((self.mcu.sets, self.mcu.actions), (1, 0))

    def test_stop_after_dispatch_while_view_still_idle(self):
        self.poll(0)
        self.cmd(200, ":edge")
        self.poll(500)
        self.assertEqual(self.cmd(1000, "get_down"), "down action 2 1")
        self.cmd(1010, ":idle")
        self.assertEqual(self.cmd(1020, "result 2 1 0"), "ok")
        self.assertEqual(self.cmd(1500, "get_down"), "down action 2 2")
        self.assertEqual(self.cmd(1510, "result 2 2 0"), "ok")
        self.assertNotIn("action", self.cmd(2000, "get_down"))

    def test_set_timeout_and_late_success(self):
        self.poll(0)
        self.cmd(200, ":edge")
        self.assertEqual(self.cmd(500, "get_down"), "down set_properties 2 4 3")
        self.cmd(4700, ":view")
        self.assertEqual(self.cmd(4750, "result 2 4 0"), "error")
        for ms in (5000, 7000, 7500):
            self.poll(ms)
        self.assertEqual(self.mcu.actions, 0)

    def test_network_indicator(self):
        for i, (inputs, expected) in enumerate(
            [("01", "offline"), ("11", "local"), ("00", "unprov"), ("10", "local")]
        ):
            ms = i * 500
            self.assertEqual(self.cmd(ms, ":network " + inputs), "network " + expected + " 1")
            self.assertEqual(self.cmd(ms, "get_down"), "down MIIO_net_change " + expected)

    def test_superseding_mode_sends_one_start(self):
        self.poll(0)
        self.cmd(200, ":edge")
        self.poll(500)
        self.cmd(550, ":edge")
        for ms in (1000, 1500, 2000):
            self.poll(ms)
        self.assertEqual((self.mcu.sets, self.mcu.actions), (2, 1))

    def test_sdk_stop_between_mode_and_start(self):
        self.poll(0)
        self.cmd(200, ":edge")
        self.assertIn("op=0 run=2", self.poll(500))
        self.assertEqual(self.cmd(510, ":sdk-idle"), "queued 0")
        self.assertEqual(self.cmd(520, ":depth"), "queue 0")
        self.assertNotIn("action", self.cmd(1000, "get_down"))

    def test_sdk_fresh_idle_and_rejected_or_expired_start_clear_selection(self):
        self.poll(0)
        self.cmd(200, ":edge")
        self.poll(500)
        self.assertEqual(self.cmd(1000, "get_down"), "down action 2 1")
        self.cmd(1010, "result 2 1 0")
        self.cmd(1020, ":view")
        self.assertEqual(self.cmd(1030, ":selected"), "selected 1")
        self.cmd(1040, "properties_changed 2 1 1")
        self.cmd(1050, ":view")
        self.assertEqual(self.cmd(1060, ":sdk-idle"), "unchanged")
        self.cmd(1100, ":edge")
        self.assertEqual(self.cmd(1500, "get_down"), "down set_properties 2 4 3")
        self.assertEqual(self.cmd(1510, "result 2 4 -4003"), "ok")
        self.cmd(1520, ":view")
        self.assertEqual(self.cmd(1530, ":selected"), "selected 2")
        self.cmd(1600, ":edge")
        self.assertEqual(self.cmd(2000, "get_down"), "down set_properties 2 4 3")
        self.cmd(6200, ":view")
        self.assertEqual(self.cmd(6210, ":selected"), "selected 2")

    def test_stop_after_start_ack_consumed_before_running(self):
        self.poll(0)
        self.cmd(200, ":edge")
        self.poll(500)
        self.assertEqual(self.cmd(1000, "get_down"), "down action 2 1")
        self.assertEqual(self.cmd(1010, "result 2 1 0"), "ok")
        self.assertIn("op=0 run=2", self.cmd(1020, ":view"))
        self.assertEqual(self.cmd(1030, ":sdk-idle"), "queued 0")
        self.assertEqual(self.cmd(1500, "get_down"), "down action 2 2")
        self.assertEqual(self.cmd(1510, "result 2 2 0"), "ok")
        self.cmd(1520, ":idle")
        self.assertNotIn("action", self.cmd(2000, "get_down"))

    def test_no_extra_stop_after_running_then_idle(self):
        self.poll(0)
        self.cmd(200, ":edge")
        self.poll(500)
        self.poll(1000)
        self.assertEqual(self.cmd(1010, "properties_changed 2 1 1"), "ok")
        self.assertIn("op=0 run=2", self.cmd(1020, ":view"))
        self.cmd(1030, ":idle")
        self.assertNotIn("action", self.cmd(1500, "get_down"))

    def test_no_extra_stop_after_rejected_start(self):
        self.poll(0)
        self.cmd(200, ":edge")
        self.poll(500)
        self.assertEqual(self.cmd(1000, "get_down"), "down action 2 1")
        self.assertEqual(self.cmd(1010, "result 2 1 -4003"), "ok")
        self.cmd(1020, ":view")
        self.cmd(1030, ":idle")
        self.assertNotIn("action", self.cmd(1500, "get_down"))

    def test_explicit_telemetry_and_preferences(self):
        self.mcu.p[9, 3], self.mcu.p[9, 4] = 2147483648, 4294967295
        self.poll(0)
        self.assertEqual(self.cmd(10, ":cached 9 4"), "absent")
        for ms, request, checks in [
            (500, ":history", {"9 3": "2147483648", "9 4": "4294967295", "9 5": "2410"}),
            (1000, ":supplies", {"11 2": "14400", "14 1": "70", "15 2": "5400"}),
            (1500, ":prefs", {"4 1": "1", "4 2": "60", "12 1": "0", "12 2": "0"}),
            (2000, ":prefs-set", {}),
            (2500, ":prefs", {"4 1": "0", "4 2": "42", "12 1": "8", "12 2": "1"}),
        ]:
            self.assertEqual(self.cmd(ms, request), "queued 1")
            self.assertIn("op=0 run=2", self.poll(ms))
            for key, value in checks.items():
                self.assertEqual(self.cmd(ms, ":cached " + key), value)
        self.assertEqual((self.mcu.gets, self.mcu.sets, self.mcu.actions), (4, 1, 0))
        self.assertEqual((self.mcu.reports, self.mcu.acks), (1, 6))

    def test_edge_until_stop(self):
        self.poll(0)
        self.assertEqual(self.cmd(200, ":edge"), "queued 2")
        self.assertIn("op=0 run=2", self.poll(500))
        self.assertIn("op=1 run=1", self.poll(1000))
        self.assertEqual(self.cmd(1100, ":auto"), "queued 0")
        self.assertIn("op=1 run=1", self.poll(1500))
        # Under the simulated MCU's pause assumption Stop first pauses a
        # running sweep. A second Stop from Paused completes the task.
        self.assertEqual(self.cmd(1600, ":idle"), "queued 1")
        self.assertIn("op=2 run=1", self.poll(2000))
        self.assertEqual(self.cmd(2100, ":idle"), "queued 1")
        final = self.poll(2500)
        self.assertIn("op=0 run=2", final)
        self.assertIn("completion=1", final)
        self.assertEqual(
            [
                x
                for x in self.wire
                if x.startswith(("ESP > down action ", "ESP > down set_properties "))
            ],
            [
                "ESP > down set_properties 2 4 3",
                "ESP > down action 2 1",
                "ESP > down action 2 2",
                "ESP > down action 2 2",
            ],
        )

    def test_event_argument_contract(self):
        for frame, expected in [
            ("event_occured 7 2", "ok"),
            (r'event_occured 9 1 6 "{\"area\": 42}"', "ok"),
            ("event_occured 7 2 1", "error"),
            ('event_occured 7 2 1 "[]"', "error"),
            ("event_occured 9 1 6 42", "error"),
        ]:
            with self.subTest(frame=frame):
                self.assertEqual(self.cmd(0, frame), expected)
        self.assertEqual(self.cmd(1, ":cached 9 6"), "absent")
        self.assertEqual(self.cmd(1, ":depth"), "queue 0")

    def test_invalid_telemetry_keeps_previous_cache(self):
        self.assertEqual(self.cmd(0, "properties_changed 9 4 4294967295 15 2 9000"), "ok")
        # A refused value must not suppress a valid one from the same frame.
        self.assertEqual(self.cmd(1, "properties_changed 9 4 4294967296 15 2 9001 3 1 62"), "ok")
        self.assertEqual(self.cmd(2, ":cached 9 4"), "4294967295")
        self.assertEqual(self.cmd(2, ":cached 15 2"), "9000")
        self.assertEqual(self.cmd(2, ":cached 3 1"), "62")

    def test_invalid_preference_skips_dispatch(self):
        self.assertEqual(self.cmd(0, ":invalid-volume"), "queued 0")
        self.assertEqual(self.cmd(0, ":depth"), "queue 0")
