"""Pure Python tests of the synthetic MCU, without ESP or serial dependencies."""

import unittest

from sim.rvc.amicro import Amicro, CHARGE, FAN, MOP, STATE


class SimTests(unittest.TestCase):
    def test_fragmented_and_coalesced(self):
        m = Amicro(mop=True)
        self.assertEqual(m.tick(0), b"get_down\r")
        self.assertEqual(m.tick(0.4), b"")
        self.assertEqual(m.feed(b"down get_pro", 0), b"")
        out = m.feed(b"perties 2 4 2 5 2 6\rok\r", 0.1)
        self.assertTrue(out.startswith(b"result 2 4 0 1 2 5 0 2 2 6 0 1\rproperties_changed "))
        self.assertTrue(out.endswith(b"16 1 1\r"))
        self.assertEqual(m.feed(b"ok\r\n", 0.2), b"")
        self.assertEqual(m.tick(0.5), b"get_down\r")
        self.assertEqual(
            m.feed(b"down get_properties 2 1 2 2 3 1 3 2 16 1\r", 0.5),
            b"result 2 1 0 5 2 2 0 0 3 1 0 75 3 2 0 1 16 1 0 1\r",
        )

    def test_delayed_uart_does_not_interleave_poll_and_result(self):
        peer = Amicro(idle=True)
        self.assertEqual(peer.tick(0), b"get_down\r")
        peer.feed(b"down none\rok\r", 0.1)
        self.assertEqual(peer.tick(0.5), b"get_down\r")
        self.assertEqual(peer.tick(1.0), b"")  # Waiting on a delayed down frame.
        self.assertEqual(peer.feed(b"down action 2 1\r", 1.1), b"result 2 1 0\r")
        self.assertEqual(peer.tick(1.6), b"")  # Await ACK even across a poll period.
        self.assertIn(b"properties_changed 2 1 2", peer.feed(b"ok\r", 1.7))
        self.assertEqual(peer.tick(2.2), b"")
        self.assertEqual(peer.feed(b"ok\r", 2.3), b"")
        self.assertEqual(peer.tick(2.3), b"get_down\r")
        # A lost response cannot keep the simulated MCU silent indefinitely.
        self.assertEqual(peer.tick(6.3), b"get_down\r")

    def test_result_ack_before_report(self):
        m = Amicro()
        self.assertEqual(m.feed(b"down set_properties 2 6 3\r", 0), b"result 2 6 0\r")
        self.assertEqual(m.p[FAN], 3)
        self.assertIn(b"2 6 3", m.feed(b"ok\r", 0))
        self.assertEqual(m.feed(b"ok\r", 0), b"")
        self.assertEqual(m.feed(b"down action 2 1\r", 0), b"result 2 1 0\r")
        self.assertIn(b"2 1 2", m.feed(b"ok\r", 0))
        self.assertEqual(m.p[CHARGE], 0)

    def test_go_home_and_cancel(self):
        m = Amicro(idle=True, battery=100)
        self.assertEqual(m.command("down action 13 1", 0), "result 13 1 0")
        self.assertEqual(m.p[STATE], 6)
        self.assertEqual(m.command("down action 13 2", 4), "result 13 2 0")
        m.tick(14)
        self.assertEqual(m.p[STATE], 3)
        m.command("down action 13 1", 20)
        m.tick(32)
        self.assertEqual((m.p[STATE], m.p[CHARGE]), (5, 2))
        self.assertIn(b"3 2 2", m.feed(b"down none\r", 32))

    def test_reports_never_trigger_movements(self):
        m = Amicro(idle=True)
        m.change(4, fault=6)
        self.assertIn(b"2 1 4 2 2 6", m.feed(b"down MIIO_net_change local\r", 0))
        self.assertEqual(m.command("down action 2 1", 1), "result 2 1 -4003")
        self.assertEqual(m.p[STATE], 4)
        self.assertEqual(m.command("down action 6 1", 2), "result 6 1 0")
        self.assertEqual(m.identifies, 1)
        self.assertEqual(m.p[STATE], 4)

    def test_refused_and_malformed(self):
        m = Amicro()
        self.assertEqual(m.command("down set_properties 2 6 4", 0), "result 2 6 -4003")
        self.assertEqual(m.p[FAN], 1)
        self.assertEqual(m.command("down get_properties 99 1", 0), "result 99 1 -4003")
        self.assertEqual(m.command("down action 2 3", 0), "result 2 3 -4003")
        self.assertEqual(m.command("down set_properties 13 9 60", 0), "result 13 9 -4003")
        self.assertEqual(m.feed(b"down action\rdown set_properties 2 6\r\xff\rnoise\r", 0), b"")
        self.assertEqual(m.p[MOP], 0)

    def test_statistics_and_supplies_read_only(self):
        m = Amicro()
        # Exercise values above INT32_MAX. MIoT reports these as unsigned totals.
        m.p[9, 1], m.p[9, 2], m.p[9, 5] = 65535, 0, 65535
        m.p[9, 3], m.p[9, 4] = 2147483648, 4294967295
        self.assertEqual(
            m.command("down get_properties 9 1 9 2 9 3 9 4 9 5", 0),
            "result 9 1 0 65535 9 2 0 0 9 3 0 2147483648 9 4 0 4294967295 9 5 0 65535",
        )
        self.assertEqual(
            m.command("down get_properties 11 1 11 2 14 1 14 2 15 1 15 2", 0),
            "result 11 1 0 80 11 2 0 14400 14 1 0 70 14 2 0 12600 15 1 0 60 15 2 0 5400",
        )
        original = m.p.copy()
        for service, count in ((9, 5), (11, 2), (14, 2), (15, 2)):
            for prop in range(1, count + 1):
                key = f"{service} {prop}"
                self.assertEqual(
                    m.command(f"down set_properties {key} 3", 1), f"result {key} -4003"
                )
        self.assertEqual(m.p, original)
        self.assertEqual(m.actions, 0)

    def test_audio_language_and_dnd_readback(self):
        m = Amicro()
        original_report = m.report()
        self.assertEqual(
            original_report, "properties_changed 2 1 5 2 2 0 2 4 1 2 5 2 2 6 1 3 1 75 3 2 1 16 1 0"
        )
        for values, expected in [
            ("4 1 false 4 2 0 12 1 8 12 2 true", "4 1 0 0 4 2 0 0 12 1 0 8 12 2 0 1"),
            ("4 1 1 4 2 100 12 1 0 12 2 0", "4 1 0 1 4 2 0 100 12 1 0 0 12 2 0 0"),
        ]:
            packet = f"down set_properties {values}\r".encode()
            self.assertEqual(m.feed(packet, 1), b"result 4 1 0 4 2 0 12 1 0 12 2 0\r")
            self.assertEqual(m.feed(b"ok\r", 1), b"")
            self.assertEqual(
                m.feed(b"down get_properties 4 1 4 2 12 1 12 2\r", 2),
                f"result {expected}\r".encode(),
            )
            self.assertEqual(m.feed(b"ok\r", 2), b"")
            self.assertEqual(m.report(), original_report)
        self.assertEqual(m.actions, 0)

    def test_invalid_audio_language_and_dnd_leave_state_intact(self):
        m = Amicro()
        before = m.p.copy()
        self.assertEqual(
            m.command("down set_properties 4 1 2 4 2 101 12 1 9 12 2 2", 0),
            "result 4 1 -4003 4 2 -4003 12 1 -4003 12 2 -4003",
        )
        self.assertIsNone(m.command("down set_properties 4 1 0 4 2 true", 1))
        self.assertEqual(m.p, before)
