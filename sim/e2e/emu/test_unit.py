"""Fixture tests, independent of ESP-IDF, esp-emu and the Bluetooth controller."""
import hashlib
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

from sim.e2e.emu import identity, unit
from tools import storage_layout


ROOT = Path(__file__).resolve().parents[3]
ROBOT = 'mijia.vacuum.v2'


def partition_table(csv):
    entries = storage_layout.parse_csv((ROOT / csv).read_text())
    return b''.join(struct.pack('<2sBBII16sI', b'\xaa\x50', p.type, p.subtype,
                                p.offset, p.size, p.name.encode(), 0) for p in entries)


class FixtureTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.build = Path(tmp.name)
        self.inputs = {
            'bootloader': self.build / 'bootloader/bootloader.bin',
            'partitions': self.build / 'partition_table/partition-table.bin',
            'otadata': self.build / 'ota_data_initial.bin',
            'app': self.build / 'airpurifier_3h_matter.bin',
        }
        for path in self.inputs.values():
            path.parent.mkdir(exist_ok=True)
        self.inputs['bootloader'].write_bytes(b'boot')
        self.inputs['partitions'].write_bytes(partition_table('partitions-stock.csv'))
        self.inputs['otadata'].write_bytes(b'ota')
        self.inputs['app'].write_bytes(b'app')
        self.flash = self.build / 'flash.bin'
        self.efuse = self.build / 'unit.efuse'

    def cli(self, *args):
        subprocess.run([sys.executable, unit.__file__, 'make-flash', *args,
                        '--out', self.flash, '--efuse', self.efuse], check=True, cwd=self.build)

    def test_legacy_3h_build(self):
        # A diagnostic binary larger than one production slot must remain intact.
        table = partition_table('sim/e2e/emu/partitions-e2e-test.csv')
        app = b'\xe9' * 0x160010
        self.inputs['partitions'].write_bytes(table)
        self.inputs['app'].write_bytes(app)
        self.cli('--build', self.build)
        image = self.flash.read_bytes()
        self.assertEqual(len(image), 0x400000)
        self.assertEqual(image[0x1000:0x1004], b'boot')
        self.assertEqual(image[0x8000:0x8000 + len(table)], table)
        self.assertEqual(image[0xd000:0xd003], b'ota')
        self.assertEqual(image[0x10000:0x10000 + len(app)], app)
        # Digests from the original 3H CLI at 4d907fd with the default network.
        self.assertEqual(hashlib.sha256(image[0x3f8000:0x3fc000]).hexdigest(),
                         '4fdeb354277e295c404dadfe1e001734c425202bd617dd4fa4809de595772a9e')
        self.assertEqual(hashlib.sha256(self.efuse.read_bytes()).hexdigest(),
                         '98b8a1e78ca3f077da66ab4756781b7ca0470a00f9e213833935311a807e4120')

    def test_robot_stock_slots_and_explicit_cli(self):
        self.inputs['app'] = self.build / 'robot_rvc_matter.bin'
        self.inputs['app'].write_bytes(b'robot')
        unit.make_flash(**self.inputs, flash=str(self.flash), efuse=self.efuse,
                        model=ROBOT, ssid='robot-ap', password='robot-pass')
        image = self.flash.read_bytes()
        efuse = self.efuse.read_bytes()
        self.assertEqual(len(image), 0x400000)
        self.assertEqual(len(efuse), 124)
        self.assertEqual(image[0x10000:0x10005], b'robot')
        self.assertEqual(image[0x170000:0x2d0000], b'\xff' * 0x160000)
        minvs = image[0x3f8000:0x3fc000]
        self.assertIn(b'ot_config.psm_modelmijia.vacuum.v2', minvs)
        self.assertNotIn(b'zhimi.airpurifier.mb3', minvs)
        self.assertIn(b'network.ssidrobot-ap', minvs)
        self.assertIn(b'network.passwordrobot-pass', minvs)

        self.flash.unlink()
        self.efuse.unlink()
        self.cli('--bootloader', self.inputs['bootloader'], '--partitions', self.inputs['partitions'],
                 '--otadata', self.inputs['otadata'], '--app', self.inputs['app'], '--model', ROBOT,
                 '--ssid', 'robot-ap', '--password', 'robot-pass')
        self.assertEqual(self.flash.read_bytes(), image)
        self.assertEqual(self.efuse.read_bytes(), efuse)

    def test_custom_synthetic_identity(self):
        efuse = identity.efuse_image(did=identity.SYNTHETIC_DID + 1)
        minvs = identity.minvs_image('custom-ap', 'custom-pass', model=ROBOT)
        unit.make_flash(**{k: str(v) for k, v in self.inputs.items()}, flash=self.flash,
                        efuse=str(self.efuse), efuse_bytes=efuse, minvs_bytes=minvs)
        self.assertEqual(self.flash.read_bytes()[0x3f8000:0x3fc000], minvs)
        self.assertEqual(self.efuse.read_bytes(), efuse)

    def test_run_cli_keeps_3h_defaults(self):
        with patch.object(unit, 'run', return_value=1) as run:
            result = unit.main(['run', '--esp-emu', 'esp-emu', '--flash', 'flash.bin',
                                '--efuse', 'unit.efuse', '--elf', 'app.elf'])
        self.assertEqual(result, 1)
        args = run.call_args.args[0]
        self.assertEqual((args.ssid, args.password), ('e2e-ap', 'e2e-pass-0001'))
        self.assertEqual((args.seconds, args.port, args.log), (90, 15521, 'esp-emu.log'))
