"""Checks of the harness that need no simulator run: python3 -m unittest sim.cortexsim.test_harness

They need the two checkouts (MCU_ROOT, CORTEXSIM_ROOT).
"""
import json
import socket
import struct
import threading
import unittest

from sim.cortexsim import test_emu, test_update
from sim.cortexsim.esp_side import LanUnit, miio_lan
from sim.cortexsim.lockstep import Lockstep
from sim.cortexsim.test_paired import BOARDS, particle_sample
from sim.cortexsim.unit_3h import Unit3H
from sim.purifiers.peer import PRODUCTS


# Written out, so that a scenario that is renamed, skipped by its name or lost fails here.
UPDATE = {
    'test_upgrade_from_the_stock_application_to_this_firmware',
    'test_downgrade_from_this_firmware_to_the_stock_application',
    'test_round_trip_without_a_power_cycle',
    'test_an_image_signed_with_another_key_is_refused_before_anything_is_erased',
    'test_mcu_power_cut_during_the_transfer_keeps_the_old_firmware_and_a_repeat_succeeds',
    'test_mcu_power_cut_during_the_copy_still_ends_with_the_new_firmware',
    'test_esp32_restart_during_the_transfer_keeps_the_old_firmware_and_a_repeat_succeeds',
}
EMULATION = {
    'test_the_image_boots_and_both_processors_talk_over_the_uart',
    'test_upgrade_from_the_stock_application_to_this_firmware',
    'test_downgrade_from_this_firmware_to_the_stock_application',
    'test_round_trip_without_a_power_cycle',
    'test_an_image_signed_with_another_key_is_refused_before_anything_is_erased',
    'test_mcu_power_cut_during_the_transfer_keeps_the_old_firmware_and_a_repeat_succeeds',
    'test_esp32_restart_during_the_transfer_keeps_the_old_firmware_and_a_repeat_succeeds',
}


class Scenarios(unittest.TestCase):
    def check(self, expected, case):
        self.assertEqual({name for name in dir(case) if name.startswith('test_')}, expected)

    def test_update_has_every_scenario(self):
        self.check(UPDATE, test_update.EndToEndUpdate)

    def test_emulation_has_every_scenario(self):
        self.check(EMULATION, test_emu.EndToEndEmulation)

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


class Lan(unittest.TestCase):
    token, device = bytes(16), 7

    def ask(self, others, answered=True, timeout=5):
        """One call to a unit that sends `others` (made from the request's id) before its answer. Returns the
        result and the number of requests the unit got."""
        hello = struct.pack('>HHQI', 0x2131, 32, self.device, 1) + bytes(16)
        requests = []
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as server:
            server.bind(('127.0.0.1', 0))
            server.settimeout(5)

            def answer():
                _, client = server.recvfrom(4096)
                for datagram in (hello, hello, hello):   # the last two: to hellos the host had given up
                    server.sendto(datagram, client)
                requests.append(json.loads(miio_lan.decode(self.token, self.device, server.recvfrom(4096)[0])))
                number = requests[0]['id']
                for datagram in others(number):
                    server.sendto(datagram, client)
                if answered:
                    server.sendto(self.packet({'id': number, 'result': 'ok'}), client)

            thread = threading.Thread(target=answer, daemon=True)
            thread.start()
            unit = LanUnit('127.0.0.1', self.token, port=server.getsockname()[1], timeout=timeout)
            self.addCleanup(unit.close)
            unit.hello()
            try:
                return unit.call('miIO.info'), requests
            finally:
                thread.join()
                server.settimeout(0.05)
                with self.assertRaises(TimeoutError, msg='the request was sent again'):
                    server.recvfrom(4096)

    def packet(self, content):
        return miio_lan.encode(self.token, self.device, 2, json.dumps(content))

    def test_late_answers_to_repeated_hellos_are_not_the_answer_to_the_call(self):
        result, requests = self.ask(lambda number: [])
        self.assertEqual((result, len(requests)), ('ok', 1))

    def test_only_the_datagram_with_the_id_of_the_request_is_its_answer(self):
        result, _ = self.ask(lambda number: [b'!1', self.packet({'id': number - 1, 'result': 'old'}),
                                             self.packet([]), bytes(64)])
        self.assertEqual(result, 'ok')

    def test_a_call_without_an_answer_fails_and_names_what_came_instead(self):
        with self.assertRaisesRegex(miio_lan.MiioError, 'No answer to request .*32 bytes 2131.*"old"'):
            self.ask(lambda number: [self.packet({'id': number - 1, 'result': 'old'})], answered=False, timeout=0.3)


if __name__ == '__main__':
    unittest.main()
