"""The application brings the controller firmware it belongs with (docs/MCU_UPDATE.md, "By itself").

The ESP32 image for all five purifiers, built with MCU_RELEASE_URL=http://10.0.2.1:18480/stm32 and the key of
E2E_KEYS, starts beside a 3H controller of an older version. The release server is here.
SCENARIO=release sim/cortexsim/run-curve.sh gives the inputs.
"""
import functools
import http.server
import os
from pathlib import Path
import subprocess
import sys
import threading
import unittest

from sim.cortexsim.test_curve import CurvePair

PORT = 18480
ROOT = Path(__file__).resolve().parents[2]
RELEASE = (ROOT / 'mcu-release.txt').read_text().strip()
OLDER = '0.0.1'


class ReleasePair(CurvePair):
    def __init__(self):
        super().__init__()
        self.asked = []
        folder = Path(self.scratch.name) / 'release'
        self.files = folder / 'stm32' / f'v{RELEASE}'
        self.files.mkdir(parents=True)
        asked = self.asked

        class Quiet(http.server.SimpleHTTPRequestHandler):
            def log_request(self, code='-', size='-'):
                asked.append((self.path, int(code)))

            def log_message(self, fmt, *args):
                pass

        self.server = http.server.ThreadingHTTPServer(('127.0.0.1', PORT),
                                                      functools.partial(Quiet, directory=str(folder)))
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def close(self):
        if self.server:
            self.server.shutdown()
            self.server.server_close()
            self.server = None
        super().close()

    def signed(self, version):
        """The 3H controller firmware under test, as if it were this version."""
        output = Path(self.scratch.name) / f'app-{version}.bin'
        subprocess.run([sys.executable, str(ROOT / 'tools/sign-mcu-image.py'), 'sign', '--key',
                        os.environ['E2E_KEYS'] + '/mcu.pem', '--version', f'{version}+1',
                        os.environ['E2E_APP_UNSIGNED'], str(output)], check=True, stdout=subprocess.DEVNULL)
        return output

    def prepare_images_from_environment(self):
        self.prepare_images(os.environ['E2E_STANDIN_DIR'], self.signed(self.first))

    def start_pair(self, profile):
        super().start_pair(profile)
        self.mcu.set('pm_period_ms', 0)  # without the restart for PM1 and PM10 in the middle

    def start_esp_emu(self, *args, **kwargs):
        super().start_esp_emu(*args, **{**kwargs, 'download': True})

    def installed(self):
        row = self.miio_call('get_properties', [{'siid': 91, 'piid': 5}])[0]
        return row.get('value', '').split('+')[0]


class TheApplicationBringsItsController(unittest.TestCase):
    def pair(self, first):
        pair = ReleasePair()
        self.addCleanup(pair.close)
        pair.first = first
        return pair

    def test_mb3_an_older_controller_is_replaced_once(self):
        pair = self.pair(OLDER)
        (pair.files / 'mb3.signed.bin').write_bytes(pair.signed(RELEASE).read_bytes())
        pair.start_pair('mb3')
        self.assertFalse(pair.mcu.resets)
        pair.run_ms(50000)
        self.assertEqual(pair.asked, [])
        pair.run_ms(170000)
        self.assertEqual(pair.asked, [(f'/stm32/v{RELEASE}/mb3.signed.bin', 200)])
        self.assertEqual(pair.installed(), RELEASE)
        update = pair.miio_call('mcu.get_update')
        self.assertEqual((update['state'], update['result']), ('idle', 0))
        offers = pair.heard.count(b'down update_fw')
        pair.run_ms(120000)
        self.assertEqual((len(pair.asked), pair.heard.count(b'down update_fw')), (1, offers))

    def test_mb3_without_a_usable_file_nothing_happens(self):
        for file in ('none', 'garbage', 'older'):
            pair = self.pair(OLDER)
            if file != 'none':
                (pair.files / 'mb3.signed.bin').write_bytes(
                    b'\0' * 180000 if file == 'garbage' else pair.signed(OLDER).read_bytes())
            pair.start_pair('mb3')
            pair.run_ms(200000)
            self.assertEqual(len(pair.asked), 1, file)
            self.assertNotIn(b'update_fw', bytes(pair.heard), file)
            self.assertFalse(pair.mcu.resets, file)
            self.assertEqual(pair.installed(), OLDER, file)
            update = pair.miio_call('mcu.get_update')  # nothing the owner has to look after
            self.assertEqual((update['state'], update['boot'], update['app']), ('idle', 0, 0), file)
            pair.close()

    def test_mb3_the_right_controller_asks_for_nothing(self):
        pair = self.pair(RELEASE)
        pair.start_pair('mb3')
        pair.run_ms(150000)
        self.assertEqual((pair.installed(), pair.asked), (RELEASE, []))


if __name__ == '__main__':
    unittest.main()
