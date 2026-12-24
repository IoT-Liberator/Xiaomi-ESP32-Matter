"""ESP32 firmware in esp-emu and the matching controller firmware on its board in CortexSim: Elite (meb1),
4 (mb5), 4 Pro (vb4) and Smartmi (za1). Only the two firmware images exchange MIIO frames.

One test per product. A board the pinned simulator does not have is a failure, not a skip. sim/cortexsim/run-paired.sh selects a product and gives the inputs.
"""
import hashlib
import json
import os
from pathlib import Path
import sys
import unittest

from sim.cortexsim.esp_side import EspSide
from sim.cortexsim.lockstep import MCU_ROOT
from cortexsim_cosim import binary, elf  # its path is set by lockstep
from sim.e2e.emu import unit
from sim.purifiers.peer import PRODUCTS, application_name, startup
from tools.release_policy import app_descriptor

# Where each controller's application starts, the UART to the ESP32 and the one of the particle sensor.
BOARDS = {
    'meb1': (0x08008000, 1, 2),
    'mb5': (0x08008000, 1, 4),
    'vb4': (0x08008000, 4, 2),
    'za1': (0x08002000, 2, 4),
}
EEPROM_MARKER = b'smartmi_air_va2\0'


def verified_controller(profile, transfer, work):
    """Reuse the MCU repository's verifier and load only the bytes it returned."""
    sys.path.insert(0, str(MCU_ROOT / 'tools'))
    try:
        import product_transfer
    finally:
        sys.path.pop(0)
    path = Path(transfer) / f'{profile}.sim.bin'
    image = product_transfer.receive(profile, [path.read_bytes()], path.with_suffix('.json').read_bytes(),
                                     path.with_suffix('.sig'), Path(os.environ['MCU_SIGNING_PUBKEY']))
    print(f'Verified MCU transfer sha256={hashlib.sha256(image).hexdigest()}', flush=True)
    controller = work / 'controller.bin'
    controller.write_bytes(product_transfer.payload(profile, image))
    return controller


def particle_sample(index=8):
    """One synthetic H44 frame, 5 PM1, 20 PM2.5 and 80 in the third word, as the MCU repository's product suite sends."""
    frame = bytearray([0x44, 0x4D, 0, 28]) + bytearray(26)
    frame[5], frame[7], frame[9], frame[11] = 5, 20, 80, index
    return bytes(frame) + sum(frame).to_bytes(2, 'big')


class PurifierPair(EspSide):
    def start_pair(self, profile, build, mcu_elf):
        self.profile = profile
        vectors, link, self.sensor = BOARDS[profile]
        build, work = Path(build), Path(self.scratch.name)
        inputs = {k: build / name for k, name in unit.BUILD_FILES.items()}
        inputs['app'] = build / f"{application_name(profile, os.getenv('PURIFIER_VARIANT', 'sim'))}.bin"
        _, self.firmware_version = app_descriptor(inputs['app'].read_bytes())
        transfer = os.getenv('MCU_TRANSFER_ROOT')
        controller = verified_controller(profile, transfer, work) if transfer else Path(mcu_elf)
        for label, path in (('ESP32', inputs['app']), ('MCU', controller)):
            print(f'{label} sha256={hashlib.sha256(path.read_bytes()).hexdigest()}', flush=True)
        self.open_mcu(profile, [binary(controller, vectors) if transfer else elf(controller)], start=vectors, link_uart=link)
        self.mcu.set('pm_period_ms', 0)   # the board's own particle sensor: this test sends the frames
        self.mcu.eeprom_blank()
        if profile in ('mb5', 'vb4'):
            self.mcu.eeprom_write(32, EEPROM_MARKER)
        flash, efuse = work / 'flash.bin', work / 'unit.efuse'
        unit.make_flash(**inputs, flash=flash, efuse=efuse, model=PRODUCTS[profile].model)
        self.start_esp_emu(os.environ['ESP_EMU'], flash, efuse, inputs['app'].with_suffix('.elf'))
        # The MCU is held at power-on until UART1 is listening. From here the clocks step together.
        self.esp.advance(5000)
        self.esp.recv()

    def send_particle_sample(self, **fields):
        self.mcu.send(self.sensor, particle_sample(**fields))

    def readback(self, settings):
        keys = [f'{s} {p}' for s, p in settings]
        self.mark()
        result = self.miio_call('get_properties', [{'siid': s, 'piid': p} for s, p in settings])
        self.expect('down get_properties', keys,
                    [f'{key} 0 {json.dumps(value)}' for key, value in zip(keys, settings.values())])
        assert len(result) == len(settings), 'missing LAN readback'
        for row, (address, value) in zip(result, settings.items()):
            assert ((row['siid'], row['piid']) == address and row['code'] == 0
                    and type(row['value']) is type(value) and row['value'] == value), \
                f'controller readback mismatch for {address}: {row}'

    def expect(self, command, arguments, values):
        """Check the exact transaction on the wire, even if a cached value agrees."""
        query = ' '.join([command, *arguments]).encode('ascii')
        answer = ' '.join(['result', *values]).encode('ascii')
        assert query in self.heard.split(b'\r'), f'missing UART request for {command}: {bytes(self.heard)!r}'
        assert answer in self.sent.split(b'\r'), f'missing UART result for {command}: {bytes(self.sent)!r}'


class BothFirmwareImagesExchangeMiio(unittest.TestCase):
    def verify_pair(self, profile):
        pair = PurifierPair()
        self.addCleanup(pair.close)
        pair.start_pair(profile, os.environ['E2E_ESP_BUILD'], os.environ.get('E2E_MCU_ELF'))
        product = PRODUCTS[profile]
        pair.run_ms(8500)
        lines = bytes(pair.sent).decode('ascii').split('\r')
        self.assertTrue(lines[0], f'no MCU UART frames for {profile}')
        versions = [s.removeprefix('mcu_version ') for s in lines if s.startswith('mcu_version ')]
        self.assertTrue(versions and len(versions[0]) == 4 and versions[0].isdigit(), f'MCU version: {versions}')
        announcements = startup(profile, versions[0])
        self.assertEqual(lines[:len(announcements)], announcements)
        self.assertGreaterEqual(lines.count('get_down'), 3)
        self.assertIn(b'down get_properties ', pair.heard)
        self.assertIn(b'down get_properties 91 1\r', pair.heard)
        self.assertIn('result 91 1 0 1', lines)
        info = pair.miio_call('miIO.info')
        self.assertEqual((info['model'], info.get('mcu_fw_ver'), info.get('fw_ver')),
                         (product.model, versions[0], pair.firmware_version))
        print(f'miIO.info ESP32 {pair.firmware_version}, MCU {versions[0]}', flush=True)

        mode = (2, 5) if profile == 'za1' else (2, 4)
        settings = {(2, 1): True, product.favorite: product.levels - 1, mode: 2}
        pair.mark()
        result = pair.miio_call('set_properties', [{'siid': s, 'piid': p, 'value': v} for (s, p), v in settings.items()])
        self.assertEqual([row['code'] for row in result], [0] * len(settings), 'LAN control refused')
        keys = [f'{s} {p}' for s, p in settings]
        pair.expect('down set_properties', [f'{key} {json.dumps(value)}' for key, value in zip(keys, settings.values())],
                    [f'{key} 0' for key in keys])
        pair.readback(settings)

        pair.send_particle_sample()
        if profile == 'vb4':
            pair.run_ms(30)
            pair.send_particle_sample(index=39)
        pair.run_ms(60)
        particles = {(3, 6) if profile == 'za1' else (3, 4): 20}
        if profile in ('meb1', 'vb4'):
            particles[3, 8] = 8 if profile == 'meb1' else 39
            particles[3, 9] = 0 if profile == 'meb1' else 4
        pair.readback(particles)

        # The same frame through service 91: PM1 (bytes 4 and 5), PM10 (8 and 9) and the sensor kind.
        pair.readback({(91, 10): 5, (91, 11): 80, (91, 14): 'H44'})

        if profile != 'za1':
            pair.mark()
            result = pair.miio_call('action', {'siid': 9, 'aiid': 1, 'in': []})
            self.assertEqual(result['code'], 0, 'next mode action refused')
            pair.expect('down action', ['9 1'], ['9 1 0'])
            pair.readback({mode: 0})  # Favorite cycles to Auto.

    def test_meb1(self):
        self.verify_pair('meb1')

    def test_mb5(self):
        self.verify_pair('mb5')

    def test_vb4(self):
        self.verify_pair('vb4')

    def test_za1(self):
        self.verify_pair('za1')


if __name__ == '__main__':
    unittest.main()
