"""The vendor's Bluetooth LE side is in an image entirely or not at all (tools/xiaomi_ble.py)."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import size_budget  # noqa: E402
import xiaomi_ble  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
CMAKE = (ROOT / 'main/CMakeLists.txt').read_text()


def linker_map(symbols):
    lines = ['Discarded input sections', ' .text.ble_adv_arbitrate', '                0x00000000       0x10 x.o',
             'Linker script and memory map', '']
    for index, name in enumerate(symbols):
        lines += [f' .text.{name}', f'                0x{0x400d0000 + 16 * index:016x}       0x10 libmain.a(x.c.obj)',
                  f'                0x{0x400d0000 + 16 * index:016x}                {name}']
    return '\n'.join(lines) + '\n'


class XiaomiBleBuildTest(unittest.TestCase):
    def test_the_option_is_on_in_the_3h_image_only(self):
        kconfig = (ROOT / 'main/Kconfig').read_text()
        option = kconfig.split('config XIAOMI_BLE\n', 1)[1].split('config ', 1)[0]
        self.assertIn('default n', option)
        product = kconfig.split('config XIAOMI_BLE_PRODUCT_ID\n', 1)[1].split('config ', 1)[0]
        self.assertIn('default 0', product)
        self.assertIn('depends on XIAOMI_BLE', product)
        # The defaults leave it off; the 3H image turns it on (docs/DECISIONS.md, 2026-12-11), a
        # stock-MCU model does not.
        self.assertNotIn('XIAOMI_BLE', (ROOT / 'sdkconfig.defaults').read_text())
        import product_catalog
        self.assertIn('CONFIG_XIAOMI_BLE=y', product_catalog.kconfig_text('zhimi.airpurifier.mb3').split())
        self.assertNotIn('XIAOMI_BLE', product_catalog.kconfig_text('zhimi.airp.mb4a'))
        self.assertEqual((ROOT / 'tools/xiaomi-ble.kconfig').read_text().split(), ['CONFIG_XIAOMI_BLE=y'])
        # The security manager stays off: the vendor's side does not get link-layer pairing.
        self.assertIn('CONFIG_BT_NIMBLE_SECURITY_ENABLE=n', (ROOT / 'sdkconfig.defaults').read_text())

    def test_sources_and_redirections_are_only_under_the_option(self):
        self.assertEqual(xiaomi_ble.cmake_problems(CMAKE), [])
        self.assertEqual(sorted(xiaomi_ble.SOURCES),
                         sorted(path.name for pattern in ('ble_*.c', 'xiaomi_beacon.c', 'xiaomi_ble_*.c')
                                for path in (ROOT / 'main').glob(pattern)))
        # The redirections of the storage gate are found beside these, untouched.
        import storage_layout
        self.assertEqual(sorted(storage_layout.gate_wrapped_symbols(CMAKE)), sorted(storage_layout.GATE_WRAPPED))

    def test_a_source_or_a_redirection_outside_the_option_is_found(self):
        moved = CMAKE.replace('set(APP_REQUIRES', 'list(APPEND APP_SRCS "ble_router.c")\nset(APP_REQUIRES', 1)
        self.assertIn('ble_router.c is built without CONFIG_XIAOMI_BLE', xiaomi_ble.cmake_problems(moved))
        missing = CMAKE.replace('"ble_router.c"', '', 1)
        self.assertIn('ble_router.c is not built under CONFIG_XIAOMI_BLE', xiaomi_ble.cmake_problems(missing))
        fewer = CMAKE.replace(' ble_gap_adv_active', '', 1)
        self.assertTrue(any('redirects' in problem for problem in xiaomi_ble.cmake_problems(fewer)))
        loose = CMAKE + '\ntarget_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=ble_gap_adv_stop")\n'
        self.assertIn('a NimBLE function is redirected without CONFIG_XIAOMI_BLE', xiaomi_ble.cmake_problems(loose))
        self.assertTrue(xiaomi_ble.cmake_problems('idf_component_register()'))

    def test_an_image_has_all_of_it_or_none(self):
        on, off = 'CONFIG_BT_ENABLED=y\nCONFIG_XIAOMI_BLE=y\n', 'CONFIG_BT_ENABLED=y\n# CONFIG_XIAOMI_BLE is not set\n'
        everything = size_budget.linked_symbols(linker_map(xiaomi_ble.SYMBOLS), set(xiaomi_ble.SYMBOLS))
        self.assertEqual(everything, set(xiaomi_ble.SYMBOLS))
        self.assertEqual(xiaomi_ble.link_problems(on, everything), [])
        self.assertEqual(len(xiaomi_ble.link_problems(off, everything)), len(xiaomi_ble.SYMBOLS))
        # A discarded section does not count as linked.
        nothing = size_budget.linked_symbols(linker_map(()), set(xiaomi_ble.SYMBOLS))
        self.assertEqual(nothing, set())
        self.assertEqual(xiaomi_ble.link_problems(off, nothing), [])
        self.assertEqual(len(xiaomi_ble.link_problems(on, nothing)), len(xiaomi_ble.SYMBOLS))
        for name in xiaomi_ble.SYMBOLS:
            one = size_budget.linked_symbols(linker_map((name,)), set(xiaomi_ble.SYMBOLS))
            self.assertEqual(xiaomi_ble.link_problems(off, one), [f'{name} is linked although CONFIG_XIAOMI_BLE is off'])
            rest = everything - {name}
            self.assertEqual(xiaomi_ble.link_problems(on, rest), [f'{name} is not linked although CONFIG_XIAOMI_BLE is on'])


if __name__ == '__main__':
    unittest.main()
