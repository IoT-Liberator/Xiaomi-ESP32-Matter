"""The filter with a readable tag, and what charges the air, over MIIO LAN: the ESP32 image for all five purifiers with
the controllers of Elite, 4, 4 Pro and Smartmi. The 3H counts in its settings memory, which the MCU repository tests, and the ESP32 passes
its addresses through. sim/cortexsim/run-curve.sh gives the inputs, with SCENARIO=filter.
"""
import unittest

from sim.cortexsim.test_curve import CurvePair

HOURS = 100
# Filter life and used hours as reported, where the used hours are set, how a filter is reset, and the outputs.
MODELS = {
    'meb1': ((4, 1), (4, 3), (10, 1), None, {(2, 6): 'plasma', (2, 7): 'uv'}, (2, 1)),
    'mb5': ((4, 1), (4, 3), (10, 1), (4, 1), {(2, 6): 'ionizer'}, (2, 1)),
    'vb4': ((4, 1), (4, 3), (10, 1), (4, 1), {(2, 6): 'ionizer'}, (2, 1)),
    'za1': ((4, 3), (4, 5), (9, 2), None, {}, (2, 1)),
}


class FilterAndOutputs(unittest.TestCase):
    def get(self, *addresses):
        rows = self.pair.miio_call('get_properties', [{'siid': s, 'piid': p} for s, p in addresses])
        for row in rows:
            self.assertEqual(row['code'], 0, row)
        return [row['value'] for row in rows]

    def put(self, address, value):
        (row,) = self.pair.miio_call('set_properties', [{'siid': address[0], 'piid': address[1], 'value': value}])
        self.assertEqual(row['code'], 0, row)

    def verify(self, profile):
        life, used, write, reset, outputs, power = MODELS[profile]
        self.pair = pair = CurvePair()
        self.addCleanup(pair.close)
        pair.fit = lambda mcu: (mcu.set('filter_tag', 1), mcu.set('filter_used_s', HOURS * 3600))
        pair.start_pair(profile)
        pair.run_ms(15000)
        percent, hours = self.get(life, used)
        self.assertIn(hours, (HOURS, HOURS + 1))
        self.assertTrue(90 <= percent <= 99, percent)
        # A smaller number of hours set by the host reaches the tag, then a reset does.
        self.put(write, 10)
        pair.run_ms(3000)
        self.assertEqual(pair.mcu.get()['filter_used_s'] // 3600, 10)
        if reset:
            answer = pair.miio_call('action', {'siid': reset[0], 'aiid': reset[1], 'in': []})
            self.assertEqual(answer['code'], 0)
        else:
            self.put(write, 0)
        pair.run_ms(3000)
        self.assertLess(pair.mcu.get()['filter_used_s'], 60)
        self.assertEqual(self.get(life, used), [100, 0])
        # Outputs follow their setting while the fan runs, and only then.
        for setting, output in outputs.items():
            self.assertEqual(pair.mcu.get()[output], 0, f'{output} with the unit off')
        self.put(power, True)
        pair.run_ms(8000)
        for setting, output in outputs.items():
            self.assertEqual(self.get(setting), [True])
            self.assertEqual(pair.mcu.get()[output], 1, output)
            self.put(setting, False)
            pair.run_ms(500)
            self.assertEqual(pair.mcu.get()[output], 0, output)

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
