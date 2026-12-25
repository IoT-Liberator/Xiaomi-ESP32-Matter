"""PM1 and PM10 exist in Matter only where the particle sensor supplies them (docs/MATTER_FEATURES.md).

The simulated sensor is an H44, which does: the first start registers neither, the ESP32 restarts once and then has
both. Then an H43 takes its place, as in many a 3H. It measures PM2.5 alone, and one more restart takes both away.
Elite and Smartmi controllers accept no H43. `SCENARIO=particles sim/cortexsim/run-curve.sh` gives the inputs.
"""
import re
import unittest

from sim.cortexsim.test_curve import CurvePair
from sim.cortexsim.test_paired import BOARDS

SENSOR = {profile: board[2] for profile, board in BOARDS.items()} | {'mb3': 6}


def h43_frame():
    frame = bytearray([0x43, 0x4D, 0, 28]) + bytearray(26)
    frame[7] = frame[13] = 20
    return bytes(frame) + sum(frame).to_bytes(2, 'big')


class Particles(unittest.TestCase):
    def changes(self, pair):
        """Each restart for it: (what the sensor supplies, what the start before it had registered)."""
        log = bytes(pair.esp.console)
        found = [(int(a), int(b)) for a, b in
                 re.findall(rb'PM1 and PM10 of the sensor: (\d), registered (\d): restarting', log)]
        # On a busy host the emulated Bluetooth controller can stay silent after a restart. The ESP32 then gives the
        # start of endpoints 6 to 12 up after a minute, with a restart of its own. That one is not counted.
        silent = log.count(b'EP 6-12 start over 60 s') if b'Resetting state; reason=12' in log else 0
        self.assertEqual(log.count(b'Loaded app from partition at offset '), 1 + len(found) + silent,
                         'another restart; ' + '\n'.join(
                             line for line in log.decode(errors='replace').split('\n')
                             if line.startswith(('E (', 'rst:', 'abort', 'Guru', 'assert', 'Backtrace'))
                             and 'Resetting state' not in line))
        self.assertNotIn(b'Guru Meditation', log)
        return found

    def check(self, profile):
        with CurvePair() as pair:
            pair.start_pair(profile)
            pair.miio_call('set_properties', [{'did': 'power', 'siid': 2, 'piid': 2 if profile == 'mb3' else 1,
                                               'value': True}])
            pair.run_ms(110000)
            self.assertEqual(self.changes(pair), [(3, 0)])
            pair.run_ms(90000)
            self.assertEqual(self.changes(pair), [(3, 0)])
            if profile in ('meb1', 'za1'):
                return
            pair.mcu.set('pm_period_ms', 0)
            for _ in range(180):  # the kind is read once a minute, then has to last a minute
                pair.mcu.send(SENSOR[profile], h43_frame())
                pair.run_ms(1000)
            self.assertEqual(self.changes(pair), [(3, 0), (0, 3)])
            for _ in range(80):
                pair.mcu.send(SENSOR[profile], h43_frame())
                pair.run_ms(1000)
            self.assertEqual(self.changes(pair), [(3, 0), (0, 3)])

    def test_mb3(self):
        self.check('mb3')

    def test_meb1(self):
        self.check('meb1')

    def test_mb5(self):
        self.check('mb5')

    def test_vb4(self):
        self.check('vb4')

    def test_za1(self):
        self.check('za1')


if __name__ == '__main__':
    unittest.main()
