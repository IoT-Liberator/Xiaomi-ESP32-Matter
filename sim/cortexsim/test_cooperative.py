"""Cooperative Auto over UART between the ESP32 and five controller images.

Run sim/cooperative/run.sh to prepare the controller images. Keep MCU_ROOT
at the normal ESP32 harness pin for the 3H stand-ins. Run the desired
profile with SCENARIO=cooperative sim/cortexsim/run-curve.sh mb3 build-matter.
The ESP32 has a synthetic LAN identity and no commissioned fabrics.
"""

import os
import struct
import unittest

from sim.cortexsim.lockstep import REPO
from sim.cortexsim.test_curve import ACTIVE, CurvePair
from sim.cortexsim.test_paired import BOARDS
from cortexsim_cosim import elf  # lockstep loads the pinned simulator client

REVISION = (REPO / 'sim/cooperative/mcu-revision.txt').read_text().strip()
TARGET = REPO / 'build/cooperative' / REVISION / 'source/mcu/target'


class CooperativePair(CurvePair):
    """Use the cooperative image while keeping the stock harness and its packer."""

    def prepare_images_from_environment(self):
        self.prepare_images(os.environ['E2E_STANDIN_DIR'], TARGET / 'pack/mb3.bin')

    def open_mcu(self, board, image, **options):
        if board in BOARDS:
            image = [elf(TARGET / board / 'thumbv7em-none-eabihf/release/purifier')]
        super().open_mcu(board, image, **options)


class LostOpenAck(CooperativePair):
    """The MCU commits the session but its first positive acknowledgement is lost."""

    dropped = False

    def exchange(self, ms, received):
        ack = b'result 91 53 0\r'
        if not self.dropped and ack in received:
            received = received.replace(ack, b'', 1)
            self.dropped = True
        return super().exchange(ms, received)


class CooperativeAuto(unittest.TestCase):
    def assert_curves(self, pair, retained):
        """Local defaults already run at controller startup. Each revision starts at zero."""
        states, writes = pair.states(), pair.sets()
        self.assertTrue(states)
        first, last = states[0], states[-1]
        self.assertEqual(first[ACTIVE], '1')
        if retained is None:
            self.assertEqual((first[5], first[9]), ('0', '0'))
        else:
            self.assertEqual([first[5:9], first[9:13]], retained)
        self.assertEqual(set(writes), {0, 1})
        for values in writes.values():
            self.assertGreater(int(values[0]), 0)
        self.assertEqual(last[ACTIVE], '1')
        self.assertEqual([last[5:9], last[9:13]], [writes[0], writes[1]])
        return [writes[0], writes[1]]

    def assert_local_session(self, pair, session, retained=None):
        """One new session and no external participation without an authorized request."""
        pair.run_ms(15000)
        writes = [line for line in pair.heard.split(b'\r')
                  if line.startswith((b'down air_', b'down get_properties 91 50'))]
        prefix = struct.pack('<II', session, 1)
        self.assertEqual(writes, [
            b'down get_properties 91 50',
            b'down air_get 91 58',
            b'down air_set 91 53 "' + prefix.hex().encode() + b'00"',
            b'down air_get 91 58',
        ])
        self.assertTrue(b'result 91 50 0 "010818303c3f01"\r' in pair.sent)
        self.assertTrue(b'result 91 53 0\r' in pair.sent)
        status = prefix + struct.pack('<BBBBIi', 1, 0, 0, 0, 0, 0)
        self.assertTrue(b'result 91 58 0 "' + status.hex().encode() + b'"\r' in pair.sent)
        self.assertFalse(b'Guru Meditation' in pair.esp.console)
        return self.assert_curves(pair, retained)

    def assert_private_properties(self, pair):
        pair.mark()
        reads = [{'siid': 91, 'piid': p} for p in (50, 54, 55, 56, 58)]
        writes = [{'siid': 91, 'piid': p, 'value': '010000000200000001'} for p in (57, 59)]
        for method, batch in [('get_properties', reads), ('set_properties', writes)]:
            rows = pair.miio_call(method, batch)
            self.assertEqual([row['code'] for row in rows], [-4004] * len(batch))
            self.assertFalse(any('value' in row for row in rows))
        pair.run_ms(1000)
        self.assertNotIn(b'down air_', pair.heard)
        self.assertNotRegex(bytes(pair.heard), rb'down (?:get|set)_properties 91 5[0-9]\b')

    def test_mb3_lost_open_ack(self):
        with LostOpenAck() as pair:
            pair.start_pair('mb3')
            self.assert_local_session(pair, 1)
            self.assertTrue(pair.dropped)

    def check_model(self, profile):
        with CooperativePair() as pair:
            pair.start_pair(profile)
            self.assert_local_session(pair, 1)
            self.assert_private_properties(pair)

    def test_vb4(self):
        self.check_model('vb4')

    def test_mb5(self):
        self.check_model('mb5')

    def test_meb1(self):
        self.check_model('meb1')

    def test_za1(self):
        self.check_model('za1')

    def test_mb3(self):
        with CooperativePair() as pair:
            pair.start_pair('mb3')
            curves = self.assert_local_session(pair, 1)
            self.assert_private_properties(pair)
            pair.mark()
            pair.mcu_loses_power()
            self.assertEqual(self.assert_local_session(pair, 2), curves)
            pair.mark()
            pair.esp32_restarts()
            self.assertEqual(self.assert_local_session(pair, 3, retained=curves), curves)


if __name__ == '__main__':
    unittest.main()
