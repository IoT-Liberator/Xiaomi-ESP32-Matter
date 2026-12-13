"""The effective-configuration check must catch ignored, renamed and overridden options."""
import importlib.util
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

TOOL = Path(__file__).resolve().parents[1] / 'tools/check-sdkconfig.py'
spec = importlib.util.spec_from_file_location('check_sdkconfig', TOOL)
check = importlib.util.module_from_spec(spec)
spec.loader.exec_module(check)

EFFECTIVE = '''#
# Automatically generated file
#
CONFIG_FREERTOS_UNICORE=y
# CONFIG_LWIP_DHCPS is not set
CONFIG_DEVICE_VENDOR_ID=0xFFF2
CONFIG_ESP_MAIN_TASK_STACK_SIZE=8192
CONFIG_PARTITION_TABLE_FILENAME="partitions-stock.csv"
CONFIG_MBEDTLS_GCM_SUPPORT_NON_AES_CIPHER=y
'''


class CheckSdkconfigTest(unittest.TestCase):
    def problems(self, requested):
        return check.mismatches(check.parse(requested), check.parse(EFFECTIVE))

    def test_effective_assignments_pass(self):
        self.assertEqual(self.problems('# comment\nCONFIG_FREERTOS_UNICORE=y\nCONFIG_LWIP_DHCPS=n\n'
                                       'CONFIG_DEVICE_VENDOR_ID=0xfff2\nCONFIG_ESP_MAIN_TASK_STACK_SIZE=8192\n'
                                       'CONFIG_PARTITION_TABLE_FILENAME="partitions-stock.csv"\n'), [])

    def test_unknown_name_is_reported(self):
        self.assertEqual(len(self.problems('CONFIG_LWIP_DHCP_SERVER=n\n')), 1)

    def test_overridden_values_are_reported(self):
        self.assertEqual(len(self.problems('CONFIG_LWIP_DHCPS=y\nCONFIG_FREERTOS_UNICORE=n\n'
                                           'CONFIG_ESP_MAIN_TASK_STACK_SIZE=4096\n'
                                           'CONFIG_PARTITION_TABLE_FILENAME="other.csv"\n')), 4)

    def test_later_fragment_overrides_earlier_and_exit_status(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / 'effective').write_text(EFFECTIVE)
            (root / 'first').write_text('CONFIG_LWIP_DHCPS=y\n')
            (root / 'second').write_text('# CONFIG_LWIP_DHCPS is not set\n')
            run = lambda *names: subprocess.run([sys.executable, str(TOOL), str(root / 'effective'),
                                                 *[str(root / name) for name in names]], capture_output=True)
            self.assertEqual(run('first', 'second').returncode, 0)
            self.assertNotEqual(run('second', 'first').returncode, 0)
            self.assertNotEqual(run('first').returncode, 0)

    def test_required_options(self):
        self.assertEqual(check.required(check.parse(EFFECTIVE)), [])
        off = EFFECTIVE.replace('CONFIG_MBEDTLS_GCM_SUPPORT_NON_AES_CIPHER=y',
                                '# CONFIG_MBEDTLS_GCM_SUPPORT_NON_AES_CIPHER is not set')
        self.assertEqual(len(check.required(check.parse(off))), 1)
        self.assertEqual(len(check.required(check.parse(EFFECTIVE.replace(
            'CONFIG_MBEDTLS_GCM_SUPPORT_NON_AES_CIPHER=y\n', '')))), 1)
        # The project's own defaults ask for it.
        defaults = check.parse((TOOL.parents[1] / 'sdkconfig.defaults').read_text())
        self.assertEqual(defaults.get('CONFIG_MBEDTLS_GCM_SUPPORT_NON_AES_CIPHER'), 'y')
        # The command fails with it off, even when no fragment names it.
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / 'effective').write_text(off)
            (root / 'empty').write_text('')
            self.assertNotEqual(subprocess.run([sys.executable, str(TOOL), str(root / 'effective'),
                                                str(root / 'empty')], capture_output=True).returncode, 0)


if __name__ == '__main__':
    unittest.main()
