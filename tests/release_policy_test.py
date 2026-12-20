"""Release regressions: reused numbers, downgrade tags and final-image mismatches."""
import copy
import hashlib
import runpy
from pathlib import Path
import struct
import sys
import os
import subprocess
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from xiaomi_ota import package
from release_policy import check_artifacts, check_published_tags, source_version, version_number


class VersionTests(unittest.TestCase):
    def test_order_and_bounds(self):
        self.assertEqual(version_number('0.4.1'), 4001)
        ordered = ['0.4.1', '0.4.2', '0.4.999', '0.5.0', '0.999.999', '1.0.0', '999.999.999']
        numbers = list(map(version_number, ordered))
        self.assertTrue(all(a < b for a, b in zip(numbers, numbers[1:])))
        self.assertLess(numbers[-1], 2**32)
        for bad in ['0.0.0', '0.04.1', '0.4.01', '0.4.1-rc1', '0.4.1\n', '1000.0.0', '1.1000.0', '1.0.1000']:
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                version_number(bad)

    def test_tag_only_bump_is_rejected(self):
        template = 'set(PROJECT_VER "{}" CACHE STRING "Version")\nset(PROJECT_VER_NUMBER {} CACHE STRING "Number")\n'
        self.assertEqual(source_version(template.format('0.4.1', 4001)), ('0.4.1', 4001))
        for version, number in [('0.4.1', 4), ('0.4.2', 4001), ('0.4.2', 4000), ('0.4.2', 4003)]:
            with self.subTest(version=version, number=number), self.assertRaises(ValueError):
                source_version(template.format(version, number))
        for bad in ['', template.format('0.4.1', 4001) * 2]:
            with self.assertRaises(ValueError):
                source_version(bad)

    def test_published_release_order(self):
        check_published_tags('0.4.1', ['v0.3.0', 'v0.4.0', 'v0.5.0-rc1'])
        check_published_tags('0.4.1', [])
        for prior in ['v0.4.1', 'v0.4.2', 'v1.0.0']:
            with self.subTest(prior=prior), self.assertRaises(ValueError):
                check_published_tags('0.4.1', [prior])


class ArtifactTests(unittest.TestCase):
    def setUp(self):
        self.app = bytearray(512)
        self.app[0:2] = bytes([0xE9, 1])
        struct.pack_into('<I', self.app, 28, 256)
        struct.pack_into('<I', self.app, 32, 0xABCD5432)
        self.app[48:53] = b'0.4.1'
        name = b'airpurifier_3h_matter'
        self.app[80:80 + len(name)] = name
        # The SDK supplies TLV decoding; these fixtures exercise its decoded values.
        self.header = {0: 0xFFF2, 1: 0x8001, 2: 4001, 3: '0.4.1', 4: len(self.app),
                       8: 1, 9: hashlib.sha256(self.app).digest()}
        self.ota = self.wrap(self.app)

    @staticmethod
    def wrap(app):
        return struct.pack('<IQI', 0x1BEEF11E, 18 + len(app), 2) + b'\x15\x18' + app

    def check(self, app=None, ota=None, header=None):
        return check_artifacts(self.app if app is None else app,
                               self.ota if ota is None else ota,
                               self.header if header is None else header, '0.4.1', 4001)

    def test_expected_identity(self):
        self.assertEqual(self.check()['version_number'], 4001)

    def test_xiaomi_crc32_of_esp_application(self):
        crc = 0
        for byte in self.app:
            crc ^= byte
            for _ in range(8):
                crc = (crc >> 1) ^ (0xEDB88320 if (crc & 1) else 0)
        self.assertEqual(package(self.app), self.app + struct.pack('<I', crc))
        with self.assertRaises(ValueError):
            package(self.ota)

    def test_purifier_candidate_project_names(self):
        for profile in ('meb1', 'mb5', 'vb4', 'za1'):
            project = f'airpurifier_{profile}_matter'
            app = self.app.copy()
            app[80:112] = project.encode().ljust(32, b'\0')
            header = {**self.header, 9: hashlib.sha256(app).digest()}
            ota = self.wrap(app)
            with self.subTest(project=project):
                self.assertEqual(check_artifacts(app, ota, header, '0.4.1', 4001,
                                                 expected_project=project)['version_number'], 4001)
                with self.assertRaisesRegex(ValueError, 'Wrong ESP application project'):
                    check_artifacts(app, ota, header, '0.4.1', 4001,
                                    expected_project=f'airpurifier_{profile}_sim')

    def test_robot_and_purifier_cannot_substitute_for_one_another(self):
        # The two applications use the same test VID/PID and release number.
        project = 'robot_rvc_matter'
        app = self.app.copy()
        app[80:112] = project.encode().ljust(32, b'\0')
        header = {**self.header, 9: hashlib.sha256(app).digest()}
        ota = self.wrap(app)
        self.assertEqual(check_artifacts(app, ota, header, '0.4.1', 4001,
                                         expected_project=project)['version_number'], 4001)
        with self.assertRaisesRegex(ValueError, 'Wrong ESP application project'):
            check_artifacts(self.app, self.ota, self.header, '0.4.1', 4001, expected_project=project)
        with self.assertRaisesRegex(ValueError, 'Wrong ESP application project'):
            self.check(app=app, ota=ota, header=header)

    def test_wrong_or_missing_header_fields(self):
        for tag in self.header:
            for missing in [False, True]:
                header = copy.deepcopy(self.header)
                if missing:
                    del header[tag]
                else:
                    header[tag] = {0: 1, 1: 2, 2: 4, 3: '0.4.0', 4: 1,
                                   8: 2, 9: bytes(32)}[tag]
                with self.subTest(tag=tag, missing=missing), self.assertRaises(ValueError):
                    self.check(header=header)
        for tag, value in [(8, True), (2, '4001'), (3, b'0.4.1')]:
            with self.subTest(tag=tag), self.assertRaises(ValueError):
                self.check(header={**self.header, tag: value})

    def test_fixed_header_and_payload(self):
        for offset, fmt, value in [(0, '<I', 0), (4, '<Q', len(self.ota) + 1),
                                   (12, '<I', 0), (12, '<I', 1025), (12, '<I', 4)]:
            ota = bytearray(self.ota)
            struct.pack_into(fmt, ota, offset, value)
            with self.subTest(offset=offset, value=value), self.assertRaises(ValueError):
                self.check(ota=ota)
        for ota in [b'', self.ota[:15], self.ota[:-1], self.ota + b'\0']:
            with self.assertRaises(ValueError):
                self.check(ota=ota)
        ota = bytearray(self.ota)
        ota[-1] ^= 1
        with self.assertRaises(ValueError):
            self.check(ota=ota)

    def test_app_descriptor_is_bound_to_release(self):
        for offset, data in [(0, b'\0'), (1, b'\0'), (28, struct.pack('<I', 255)),
                             (28, struct.pack('<I', 1024)), (32, b'\0\0\0\0'),
                             (48, b'0.4.0'), (48, b'x' * 32), (80, b'wrong-project')]:
            app = self.app.copy()
            app[offset:offset + len(data)] = data
            header = {**self.header, 9: hashlib.sha256(app).digest()}
            with self.subTest(offset=offset), self.assertRaises(ValueError):
                self.check(app=app, ota=self.wrap(app), header=header)


class RobotProfileTests(unittest.TestCase):
    def setUp(self):
        repo = Path(__file__).resolve().parents[1]
        self.verify = runpy.run_path(str(repo / 'tools/verify-rvc-release.py'))['check_profile']
        self.cache = '\n'.join([
            'RVC_XIAOMI_CLOUD:BOOL=ON', 'RVC_SOFTAP_OWNER:BOOL=ON', 'RVC_MIOT_CONTROL:BOOL=ON',
            'RVC_UART_DIAGNOSTICS:BOOL=ON', 'RVC_BENCH_AMICRO:BOOL=OFF', 'RVC_BENCH_J1:BOOL=OFF',
            'RVC_SOFTAP_LAB:BOOL=OFF', 'RVC_SOFTAP_ADAPTER:FILEPATH=', 'RVC_SOFTAP_UDP_PROVIDER:FILEPATH='])
        self.sources = {'robot_link.c', 'rvc_watchdog.c', 'xiaomi_cloud.cpp', 'rvc_ota.cpp',
                        'rvc_softap_owner.cpp', 'matter_rvc.cpp', 'boot_health.c'}
        self.config = '\n'.join((repo / 'robot' / f'sdkconfig.{part}').read_text()
                                for part in ('defaults', 'cloud', 'ota', 'softap-owner'))
        self.config += '\nCONFIG_SECURE_SIGNED_ON_UPDATE=y\n'

    def test_only_full_owner_profile(self):
        self.verify(self.cache, self.config, self.sources)
        for option in self.cache.splitlines():
            setting, value = option.split('=')
            replacement = {'ON': 'OFF', 'OFF': 'ON', '': 'session_provider.cpp'}[value]
            with self.subTest(setting=setting), self.assertRaises(ValueError):
                self.verify(self.cache.replace(option, setting + '=' + replacement), self.config, self.sources)
        with self.assertRaisesRegex(ValueError, '16.e1'):
            self.verify(self.cache + '\nRVC_TEMP_LOG:BOOL=ON', self.config, self.sources)
        for source in ('bench_peer.c', 'session_provider.cpp', 'rvc_softap_lab.cpp'):
            with self.subTest(source=source), self.assertRaises(ValueError):
                self.verify(self.cache, self.config, self.sources | {source})
        with self.assertRaises(ValueError):
            self.verify(self.cache, self.config, self.sources - {'rvc_watchdog.c'})

    def test_full_rejects_test_credentials_unsigned_updates_and_wrong_pid(self):
        for setting in ('ENABLE_TEST_SETUP_PARAMS=y', 'SECURE_SIGNED_ON_UPDATE=n', 'DEVICE_PRODUCT_ID=0x8002'):
            with self.subTest(setting=setting), self.assertRaises(ValueError):
                self.verify(self.cache, self.config + 'CONFIG_' + setting + '\n', self.sources)


class XiaomiIdentityConfigTests(unittest.TestCase):
    def test_effective_anti_rollback_is_rejected_before_artifact_access(self):
        repo = Path(__file__).resolve().parents[1]
        config = (repo / 'sdkconfig.defaults').read_text()
        config += '\nCONFIG_SECURE_SIGNED_ON_UPDATE=y\nCONFIG_BOOTLOADER_APP_ANTI_ROLLBACK=y\n'
        with tempfile.TemporaryDirectory() as folder:
            (Path(folder) / 'sdkconfig.validated').write_text(config)
            check = subprocess.run([sys.executable, str(repo / 'tools/verify-firmware.py'),
                                    '--build', folder], capture_output=True, text=True)
        self.assertNotEqual(check.returncode, 0)
        self.assertIn('Unexpected config: BOOTLOADER_APP_ANTI_ROLLBACK', check.stderr)

    def test_mbedtls_file_functions_are_rejected(self):
        # Off through its dependency on the directory functions of the VFS (docs/SIZE_BUDGET.md):
        # no line of sdkconfig.defaults holds it, so the verifier does.
        repo = Path(__file__).resolve().parents[1]
        config = (repo / 'sdkconfig.defaults').read_text()
        self.assertIn('\nCONFIG_VFS_SUPPORT_DIR=n\n', config)
        self.assertNotIn('\nCONFIG_MBEDTLS_FS_IO=', config)
        config += '\nCONFIG_SECURE_SIGNED_ON_UPDATE=y\nCONFIG_MBEDTLS_FS_IO=y\n'
        with tempfile.TemporaryDirectory() as folder:
            (Path(folder) / 'sdkconfig.validated').write_text(config)
            check = subprocess.run([sys.executable, str(repo / 'tools/verify-firmware.py'),
                                    '--build', folder], capture_output=True, text=True)
        self.assertNotEqual(check.returncode, 0)
        self.assertIn('Unexpected config: MBEDTLS_FS_IO', check.stderr)

    def test_native_identity_guard_rejects_block3_writer(self):
        repo = Path(__file__).resolve().parents[1]
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            # Preprocessing only: no fake API implementation or device operation.
            for name in ('esp_efuse.h', 'esp_efuse_table.h', 'esp_mac.h',
                         'mbedtls/platform_util.h', 'mbedtls/ssl.h', 'psa/crypto.h'):
                header = root / name
                header.parent.mkdir(parents=True, exist_ok=True)
                header.write_text('')
            command = [os.environ.get('CC', 'cc'), '-E', '-I', folder,
                       str(repo / 'main/xiaomi_identity.c')]
            allowed = subprocess.run(command, capture_output=True, text=True)
            self.assertEqual(allowed.returncode, 0, allowed.stderr)
            denied = subprocess.run(command + ['-DCONFIG_BOOTLOADER_APP_ANTI_ROLLBACK=1'],
                                    capture_output=True, text=True)
        self.assertNotEqual(denied.returncode, 0)
        self.assertIn('Stock Xiaomi identity occupies BLOCK3', denied.stderr)


if __name__ == '__main__':
    unittest.main()
