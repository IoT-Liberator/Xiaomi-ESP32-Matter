"""Checks of the harness that need no simulator run: python3 -m unittest sim.cortexsim.test_harness

They need the two checkouts (MCU_ROOT, CORTEXSIM_ROOT). The comparison with the Robot suites goes away with them.
"""
import re
import unittest

from sim.cortexsim import test_emu, test_update
from sim.cortexsim.lockstep import Lockstep, MCU_ROOT, REPO
from sim.cortexsim.test_paired import BOARDS, particle_sample
from sim.cortexsim.unit_3h import Unit3H
from sim.purifiers.peer import PRODUCTS


def robot_names(path):
    cases = path.read_text().split('*** Test Cases ***')[1]
    names = re.findall(r'^(\S.*)$', cases, re.MULTILINE)
    return {'test_' + re.sub(r'\W+', '_', name).lower() for name in names}


class Scenarios(unittest.TestCase):
    def check(self, suite, case):
        self.assertEqual({name for name in dir(case) if name.startswith('test_')}, robot_names(suite))

    def test_update_has_every_scenario_of_the_robot_suite(self):
        self.check(MCU_ROOT / 'sim/renode/tests/e2e_update.robot', test_update.EndToEndUpdate)

    def test_emulation_has_every_scenario_of_the_robot_suite(self):
        self.check(REPO / 'sim/e2e/e2e_emu.robot', test_emu.EndToEndEmulation)

    def test_every_product_but_the_3h_is_paired(self):
        self.assertEqual(set(BOARDS), set(PRODUCTS) - {'mb3'})


class FakeMcu:
    """Sends one byte per step, and records what it is told."""

    def __init__(self):
        self.log = []

    def run_ms(self, ms):
        self.log.append(('run', ms))

    def take(self, uart):
        return b'C'

    def send(self, uart, content):
        self.log.append(('send', uart, content))

    word = byte = None
    traps = ()

    def close(self):
        pass


class Clock(unittest.TestCase):
    def make(self, answers):
        class Side(Lockstep):
            def exchange(self, ms, received):
                self.mcu.log.append(('exchange', ms, received))
                return answers.pop(0)

        side = Side()
        self.addCleanup(side.close)
        side.mcu, side.uart = FakeMcu(), 7
        return side

    def test_an_answer_reaches_the_mcu_before_its_next_step_and_blocks_shorten_the_step(self):
        side = self.make([(b'ok', True), (b'', False), (b'', False)])
        side.run_ms(42)
        self.assertEqual(side.mcu.log, [('run', 20), ('exchange', 20, b'C'), ('send', 7, b'ok'), ('run', 2),
                                        ('exchange', 2, b'C'), ('run', 20), ('exchange', 20, b'C')])
        self.assertEqual((side.now_ms, side.sent), (42, b'CCC'))

    def test_a_condition_that_never_holds_fails_with_the_limit(self):
        side = self.make([(b'', False)] * 5)
        with self.assertRaisesRegex(AssertionError, r'not reached within 100 ms: polls > 0; at 0\.100 s'):
            side.run_until('polls > 0', 100)

    def test_an_unknown_name_in_a_condition_is_an_error(self):
        with self.assertRaises((NameError, KeyError)):
            self.make([]).holds('polled > 0')


class Limits(unittest.TestCase):
    def test_a_copy_costs_three_erases_and_16_us_a_byte(self):
        class Unit(Unit3H):
            images = {'app': bytes(175504)}

        self.assertEqual(Unit().copy_ms('app'), 3600 + 2809)


class Particles(unittest.TestCase):
    def test_frame(self):
        frame = particle_sample(index=39)
        self.assertEqual((len(frame), frame[:4], frame[7], frame[9], frame[11]), (32, b'DM\0\x1c', 20, 80, 39))
        self.assertEqual(int.from_bytes(frame[30:], 'big'), sum(frame[:30]))


if __name__ == '__main__':
    unittest.main()
