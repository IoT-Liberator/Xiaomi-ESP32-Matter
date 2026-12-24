"""AutoCurve between the ESP32 image for all five purifiers and each controller firmware (docs/AUTO_CURVE.md).

The controller publishes the curve capability, the ESP32 sends both sets, the controller takes them into use, and a
restart of the controller alone starts this over. Reached fan speeds are the MCU repository's to check.
sim/cortexsim/run-curve.sh gives the inputs.
"""
import os
from pathlib import Path
import unittest

from sim.cortexsim.esp_side import EspSide
from sim.cortexsim.test_paired import BOARDS, EEPROM_MARKER
from sim.cortexsim.unit_3h import Unit3H
from cortexsim_cosim import elf  # its path is set by lockstep
from sim.e2e.emu import unit
from sim.purifiers.peer import PRODUCTS, application_name

ACTIVE = 4  # the field of 91:30 that says the sets are in use


class CurvePair(Unit3H, EspSide):
    fit = None  # what a scenario puts into the unit before its first instruction

    def start_pair(self, profile):
        build, work = Path(os.environ['E2E_ESP_BUILD']), Path(self.scratch.name)
        if profile == 'mb3':
            self.prepare_images_from_environment()
            self.power_on_with('app')
        else:
            vectors, link, _ = BOARDS[profile]
            image = Path(os.environ['MCU_ROOT']) / f'mcu/target/{profile}/thumbv7em-none-eabihf/release/app-purifier'
            self.open_mcu(profile, [elf(image)], start=vectors, link_uart=link, after_reset='boot')
            self.mcu.eeprom_blank()
            if profile in ('mb5', 'vb4'):
                self.mcu.eeprom_write(32, EEPROM_MARKER)
        if self.fit:
            self.fit(self.mcu)
        files = {key: build / name for key, name in unit.BUILD_FILES.items()}
        files['app'] = build / f"{application_name(profile, 'all')}.bin"
        flash, efuse = work / 'esp.bin', work / 'esp.efuse'
        unit.make_flash(**files, flash=flash, efuse=efuse, model=PRODUCTS[profile].model)
        self.start_esp_emu(os.environ['ESP_EMU'], flash, efuse, files['app'].with_suffix('.elf'))
        self.esp.advance(5000)
        self.esp.recv()

    def states(self):
        """The curve states the controller sent so far, reports and answers, as lists of fields."""
        found = []
        for line in bytes(self.sent).decode('ascii', 'replace').split('\r'):
            for prefix in ('properties_changed 91 30 ', 'result 91 30 0 '):
                if line.startswith(prefix):
                    found.append(line[len(prefix):].split(' ')[0].strip('"').split(','))
        return found

    def sets(self):
        """The sets the ESP32 wrote since the mark, by number."""
        found = {}
        for line in bytes(self.heard).decode('ascii', 'replace').split('\r'):
            if line.startswith('down set_properties 91 31 '):
                which, *values = line.split(' ')[4].strip('"').split(',')
                found[int(which)] = values
        return found


class TheCurveIsTheControllersToRun(unittest.TestCase):
    def in_use(self, pair):
        """Both sets go out while they are not in use, and the controller then says that they are."""
        for _ in range(60):
            pair.run_ms(500)
            states = pair.states()
            if states and states[-1][ACTIVE] == '1' and set(pair.sets()) == {0, 1}:
                break
        states, sets = pair.states(), pair.sets()
        self.assertEqual(set(sets), {0, 1}, f'sets sent: {sets}')
        self.assertTrue(states, 'no curve state')
        self.assertEqual(states[0][ACTIVE], '0', 'in use before the ESP32 sent a set')
        self.assertEqual(states[-1][ACTIVE], '1', 'the sets were not taken into use')
        # What the controller holds is what was sent: revision, gamma, offset and cap of each set.
        pair.run_ms(1500)
        last = pair.states()[-1]
        self.assertEqual([last[5:9], last[9:13]], [sets[0], sets[1]])

    def verify(self, profile):
        pair = CurvePair()
        self.addCleanup(pair.close)
        pair.start_pair(profile)
        self.in_use(pair)
        # In use, nothing is sent again.
        pair.mark()
        pair.run_ms(12000)
        self.assertEqual(pair.sets(), {})
        # The controller alone restarts and has forgotten them.
        pair.mark()
        pair.mcu_loses_power()
        self.in_use(pair)
        self.assertNotIn('Guru Meditation', bytes(pair.esp.console).decode(errors='replace'))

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
