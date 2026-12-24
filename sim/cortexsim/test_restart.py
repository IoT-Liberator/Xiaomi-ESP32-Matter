"""A controller that hangs, seen from the ESP32 image for all five purifiers: the watchdog restarts it twice, and after
the third hang in a row it stays silent until the unit is unplugged. sim/cortexsim/run-curve.sh gives the inputs, with
SCENARIO=restart.
"""
import unittest

from sim.cortexsim.test_curve import CurvePair
from sim.purifiers.peer import PRODUCTS

BOOT = b'Loaded app from partition at offset '


class ControllerHangs(unittest.TestCase):
    def read(self):
        rows = self.pair.miio_call('get_properties', [{'siid': 91, 'piid': 7}])
        return rows[0]['code'], rows[0].get('value')

    def hang(self):
        """Holds the core at its next write to the stack. The watchdog goes on and resets the controller."""
        pair, mcu = self.pair, self.pair.mcu
        pair.mark()
        before, end = len(mcu.resets), pair.now_ms + 20000
        mcu.trap(mcu.regs()[13] - 512, 512)
        while len(mcu.resets) == before and pair.now_ms < end:
            pair.run_ms(100)
        self.assertIn(mcu.resets[-1].cause, ('IWDG', 'FWDGT'))
        pair.run_ms(15000)
        self.assertEqual(len(mcu.resets), before + 1)

    def verify(self, profile):
        self.pair = pair = CurvePair()
        self.addCleanup(pair.close)
        pair.start_pair(profile)
        pair.run_ms(20000)
        starts = pair.esp.console.count(BOOT)
        for _ in range(2):
            self.hang()
            self.assertIn(b'model ', pair.sent)
            self.assertEqual(set(pair.sets()), {0, 1}, 'curves not sent again')
            code, value = self.read()
            self.assertEqual((code, value.split(',')[0]), (0, '3'), 'the watchdog is the cause')
        self.hang()
        self.assertEqual(bytes(pair.sent).count(b'get_down'), 0, 'not silent')
        # The ESP32 stays up and says that there is no value.
        self.assertEqual(self.read(), (-4004, None))
        self.assertEqual(pair.miio_call('miIO.info')['model'], PRODUCTS[profile].model)
        self.assertEqual(pair.esp.console.count(BOOT), starts)
        pair.mark()
        pair.mcu_loses_power()
        pair.run_ms(15000)
        self.assertEqual(self.read(), (0, '0,0,0'), 'nothing is kept over a loss of power')
        self.assertEqual(set(pair.sets()), {0, 1})

    def test_mb3(self):
        self.verify('mb3')

    def test_meb1(self):
        self.verify('meb1')

    def test_mb5(self):
        self.verify('mb5')

    def test_vb4(self):
        self.verify('vb4')

    def test_za1(self):
        self.verify('za1')


if __name__ == '__main__':
    unittest.main()
