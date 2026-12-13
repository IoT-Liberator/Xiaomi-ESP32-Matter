"""SoftAP verdicts and command selection without a guest or network."""

import unittest
from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path
from unittest.mock import patch

from sim.rvc import softap_lab as lab
from sim.rvc.run import console_messages


class SoftAPTest(unittest.TestCase):
    boot = ["MJSTG1 reset", "matter_ep1"]
    ap = boot + ["settings", "joined", "ready"]
    pending = ap + ["bound", "begun", "encoded", "authorized", "staged", "left"]
    ack = pending + ["received", "ack"]
    complete = ack + ["committed", "got_ipv4"]
    connected = boot + ["got_ipv4"]

    def test_explicit_session_only(self):
        for args, selected in (([], False), (["--session"], True)):
            argv = ["softap_lab", "--build", "guest", "--case", "handoff", *args]
            with (
                patch("sys.argv", argv),
                patch.object(lab, "run", return_value=True) as run,
                redirect_stdout(StringIO()),
            ):
                self.assertEqual(lab.main(), 0)
                run.assert_called_once_with(Path("guest"), "handoff", session=selected)

    def test_reply_and_durable_station_are_distinct(self):
        self.assertTrue(lab.session_verdict("handoff", self.complete, self.connected))
        for missing in (
            "ready",
            "authorized",
            "received",
            "ack",
            "committed",
            "got_ipv4",
        ):
            first = [step for step in self.complete if step != missing]
            self.assertFalse(
                lab.session_verdict("handoff", first, self.connected), missing
            )
        for extra in ("failure", "unavailable", "staged", "reverted", "MJSTG1 reset"):
            self.assertFalse(
                lab.session_verdict("handoff", self.complete + [extra], self.connected),
                extra,
            )
        self.assertFalse(
            lab.session_verdict("handoff", self.complete, self.ap + ["got_ipv4"])
        )

    def test_rollback_requires_ap_reopen_and_no_commit(self):
        recovery = ["reverted", "settings", "joined", "ready"]
        self.assertTrue(lab.session_verdict("rollback", self.ack + recovery, []))
        self.assertFalse(lab.session_verdict("rollback", self.ack + recovery[:-1], []))
        self.assertFalse(lab.session_verdict("rollback", self.complete + recovery, []))

    def test_reset_can_precede_ack(self):
        for phase in (self.pending, self.ack):
            self.assertTrue(lab.session_verdict("interrupted", phase, self.ap))
        self.assertFalse(lab.session_verdict("interrupted", self.complete, self.ap))
        self.assertFalse(lab.session_verdict("interrupted", self.ack, self.connected))

    def test_existing_station_skips_ap(self):
        self.assertTrue(lab.session_verdict("configured", self.connected, []))
        self.assertFalse(
            lab.session_verdict("configured", self.connected + ["settings"], [])
        )

    def test_only_known_events_and_numeric_minima(self):
        raw = (
            b"RVC-LAB ap_started\n"
            b"I (9) rvc: SoftAP UDP ready\r\n"
            b"\x1b[0;32mI (10) rvc: SESSION-LAB staged\x1b[0m\r\n"
            b"SESSION-LAB ack unexpected text\n"
            b"unrelated SESSION-LAB committed\n"
            b"I (11) rvc: SESSION-LAB client_stack=322\r\n"
            b"RVC-B9 stack_min robot=14 miot_ascii=12 CHIP=23 wifi=-1\n"
            b"RVC-B9 stack_min robot=20 miot_ascii=10 CHIP=24 wifi=9\n"
            b"RVC-MEM ble_off=0 internal=1600 internal_min=1500 largest=1024\n"
            b"unrelated wifi=2 client_stack=9\n"
        )
        self.assertEqual(lab.markers(raw), ["ap_started"])
        clean = console_messages(raw)
        self.assertEqual(lab.markers(clean, lab.SESSION_MARKERS), ["ready", "staged"])
        self.assertEqual(
            lab.session_minima(clean),
            dict(
                client_stack=322,
                robot=14,
                miot_ascii=10,
                CHIP=23,
                wifi=9,
                internal_min=1500,
            ),
        )
