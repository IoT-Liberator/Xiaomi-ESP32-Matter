"""The product catalog and the final-image MIIO-extension symbol rule."""
from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from product_catalog import MODELS, Model

_CHECK_SPEC = spec_from_file_location(
    'check_mcu_link_symbols',
    Path(__file__).resolve().parents[1] / 'tools' / 'check-mcu-link-symbols.py')
_CHECK = module_from_spec(_CHECK_SPEC)
_CHECK_SPEC.loader.exec_module(_CHECK)
LinkSymbolError = _CHECK.LinkSymbolError
check_file = _CHECK.check_file

REPO = Path(__file__).resolve().parents[1]
CATALOG = REPO / 'tools' / 'product_catalog.py'
CHECK = REPO / 'tools' / 'check-mcu-link-symbols.py'

RUST = (
    'zhimi.airpurifier.mb3',
    'zhimi.airpurifier.va1',
    'zhimi.airp.mb5',
    'zhimi.airp.mb5a',
    'zhimi.airp.vb4',
    'zhimi.airp.meb1',
    'zhimi.airpurifier.za1',
    'zhimi.humidifier.ca4',
    'deerma.humidifier.jsq5',
)
STOCK = (
    'zhimi.airp.mb4a',
    'zhimi.airpurifier.mb4',
    'zhimi.airp.rmb1',
    'dmaker.fan.p18',
    'dmaker.fan.1c',
    'dmaker.fan.p33',
    'mijia.vacuum.v2',
)
CLASSES = {
    'zhimi.airpurifier.mb3': 'purifier',
    'zhimi.airpurifier.va1': 'purifier',
    'zhimi.airp.mb5': 'purifier',
    'zhimi.airp.mb5a': 'purifier',
    'zhimi.airp.vb4': 'purifier',
    'zhimi.airp.meb1': 'purifier',
    'zhimi.airpurifier.za1': 'purifier',
    'zhimi.humidifier.ca4': 'humidifier',
    'deerma.humidifier.jsq5': 'humidifier',
    'zhimi.airp.mb4a': 'purifier',
    'zhimi.airpurifier.mb4': 'purifier',
    'zhimi.airp.rmb1': 'purifier',
    'dmaker.fan.p18': 'fan',
    'dmaker.fan.1c': 'fan',
    'dmaker.fan.p33': 'fan',
    'mijia.vacuum.v2': 'vacuum',
}

# Names that mention the prefixes but are not symbols, plus ordinary symbols.
# A stock image with this listing is clean. A rust image with only this listing fails.
CLEAN_NM = """\
# comment mentioning miot_ext_tick and stm32_update_begin
main/miot_ext.c
esp-idf/main/libmain.a(miot_uart.c.obj)
400d0100 T app_main
400d0200 T miot_uart_start
400d0300 T not_miot_ext_hook
400d0400 T miot_ext
400d0500 T stm32_update
         U uart_write_bytes
"""

CLEAN_MAP = """\
Memory Configuration

Name                                            Origin             Length
FLASH                                          0x40000000         0x00400000 xr

Linker script and memory map

.text          0x400d0000        0x80
 .text.app_main
                0x400d0100        0x20 esp-idf/main/libmain.a(app_main.c.obj)
                0x400d0100                app_main
 .text.miot_uart_start
                0x400d0120        0x40 esp-idf/main/libmain.a(miot_uart.c.obj)
                0x400d0120                miot_uart_start

Discarded input sections

 .text.unused
                0x00000000        0x0 esp-idf/main/libmain.a(unused.c.obj)

Cross Reference Table

Symbol                                            File
app_main                                          esp-idf/main/libmain.a(app_main.c.obj)
"""

POLLUTED_NM = """\
400d0100 T app_main
400d0110 T miot_protocol_feed
400d1234 00000040 T miot_ext_tick
         U stm32_update_begin
"""

POLLUTED_MAP = """\
 .text.miot_protocol_feed
                0x400d1100                miot_protocol_feed
 .text.miot_ext_complete
                0x400d1234        0x40 esp-idf/main/libmain.a(miot_ext.c.obj)
                0x400d1234                miot_ext_complete
 .text.stm32_update_write
                0x400d1300        0x20 esp-idf/main/libmain.a(stm32_update.c.obj)
                0x400d1300                stm32_update_write
                              esp-idf/main/libmain.a(app_main.c.obj) (stm32_update_write)

Cross Reference Table

Symbol                                            File
miot_ext_complete                                 esp-idf/main/libmain.a(miot_ext.c.obj)
"""


def catalog(*args):
    return subprocess.run([sys.executable, str(CATALOG), *args],
                          capture_output=True, text=True)


class CatalogTests(unittest.TestCase):
    def test_rust_and_stock_lists(self):
        rust = tuple(model.id for model in MODELS if model.mcu_firmware == 'rust')
        stock = tuple(model.id for model in MODELS if model.mcu_firmware == 'stock')
        self.assertEqual(rust, RUST)
        self.assertEqual(stock, STOCK)

    def test_sixteen_models_and_no_duplicates(self):
        ids = [model.id for model in MODELS]
        self.assertEqual(len(ids), 16)
        self.assertEqual(len(ids), len(set(ids)))
        self.assertEqual(set(ids), set(RUST) | set(STOCK))
        self.assertEqual(Model._fields, ('id', 'device_class', 'mcu_firmware'))
        self.assertEqual({model.id: model.device_class for model in MODELS}, CLASSES)

    def test_kconfig_output_for_one_model_of_each_kind(self):
        rust = catalog('kconfig', 'zhimi.airpurifier.mb3')
        self.assertEqual(rust.returncode, 0, rust.stderr)
        lines = rust.stdout.splitlines()
        self.assertEqual(lines[:3], ['CONFIG_MCU_MIIO_EXT=y', 'CONFIG_SUPPORT_SCENES_CLUSTER=y',
                                     'CONFIG_ESP_MATTER_MAX_DYNAMIC_ENDPOINT_COUNT=13'])
        # No log lines of connectedhomeip, so that the image fits the stock slot.
        self.assertEqual(lines[3:], ['CONFIG_CHIP_LOG_DEFAULT_LEVEL_NONE=y',
                                     '# CONFIG_CHIP_LOG_DEFAULT_LEVEL_ERROR is not set',
                                     '# CONFIG_ESP_ERR_TO_NAME_LOOKUP is not set',
                                     'CONFIG_XIAOMI_BLE=y'])
        stock = catalog('kconfig', 'zhimi.airp.mb4a')
        self.assertEqual(stock.returncode, 0, stock.stderr)
        self.assertEqual(stock.stdout, '# CONFIG_MCU_MIIO_EXT is not set\n')

    def test_list_and_show(self):
        listed = catalog('list')
        self.assertEqual(listed.returncode, 0, listed.stderr)
        rows = [tuple(line.split()) for line in listed.stdout.splitlines()]
        self.assertEqual(rows, [(model.id, model.device_class, model.mcu_firmware) for model in MODELS])
        shown = catalog('show', 'dmaker.fan.1c')
        self.assertEqual(shown.returncode, 0, shown.stderr)
        self.assertEqual(shown.stdout,
                         'model: dmaker.fan.1c\nclass: fan\nmcu_firmware: stock\n')
        missing = catalog('show', 'no.such.model')
        self.assertNotEqual(missing.returncode, 0)


class SymbolTests(unittest.TestCase):
    def check(self, model, text):
        with tempfile.NamedTemporaryFile('w', encoding='utf-8', delete=False) as handle:
            handle.write(text)
            path = handle.name
        try:
            check_file(model, path)
        finally:
            Path(path).unlink()

    def test_stock_clean(self):
        self.check('zhimi.airp.mb4a', CLEAN_NM)
        self.check('dmaker.fan.p18', CLEAN_MAP)
        self.check('mijia.vacuum.v2', CLEAN_NM + CLEAN_MAP)

    def test_stock_polluted(self):
        for text in (POLLUTED_NM, POLLUTED_MAP):
            with self.subTest(text=text.splitlines()[0]), self.assertRaises(LinkSymbolError) as caught:
                self.check('zhimi.airpurifier.mb4', text)
            self.assertIn('zhimi.airpurifier.mb4', str(caught.exception))

    def test_rust_with_symbols(self):
        self.check('zhimi.airpurifier.mb3', POLLUTED_NM)
        self.check('deerma.humidifier.jsq5', POLLUTED_MAP)
        self.check('zhimi.humidifier.ca4',
                   '400d0100 T miot_uart_start\n400d0200 T miot_ext_tick\n'
                   '400d0300 T stm32_update_begin\n')

    def test_rust_update_symbol_is_not_ext(self):
        with self.assertRaises(LinkSymbolError) as caught:
            self.check('zhimi.airpurifier.za1',
                       '400d0100 T miot_uart_start\n400d0200 T stm32_update_begin\n')
        self.assertIn('no miot_ext_ symbol', str(caught.exception))

    def test_every_image_contains_miot(self):
        for model in ('zhimi.airp.mb4a', 'zhimi.airpurifier.mb3'):
            with self.subTest(model=model), self.assertRaises(LinkSymbolError) as caught:
                self.check(model, '400d0100 T app_main\n400d0200 T stm32_update_begin\n')
            self.assertIn('no miot_ symbol', str(caught.exception))

    def test_mlink_is_refused_everywhere(self):
        for model in ('zhimi.airp.mb4a', 'zhimi.airpurifier.mb3'):
            with self.subTest(model=model), self.assertRaises(LinkSymbolError) as caught:
                self.check(model, '400d0100 T miot_uart_start\n400d0110 T miot_ext_tick\n'
                                  '400d0200 T mlink_decode_frame\n')
            self.assertIn('mlink_decode_frame', str(caught.exception))

    def test_rust_without_symbols(self):
        for text in (CLEAN_NM, CLEAN_MAP):
            with self.subTest(text=text.splitlines()[0]), self.assertRaises(LinkSymbolError) as caught:
                self.check('zhimi.airpurifier.va1', text)
            self.assertIn('zhimi.airpurifier.va1', str(caught.exception))

    def test_cli_on_a_map_and_an_nm_listing(self):
        with tempfile.TemporaryDirectory() as folder:
            listing = Path(folder)
            clean = listing / 'clean.nm'
            dirty = listing / 'dirty.map'
            clean.write_text(CLEAN_NM, encoding='utf-8')
            dirty.write_text(POLLUTED_MAP, encoding='utf-8')
            stock = subprocess.run([sys.executable, str(CHECK), 'dmaker.fan.p33', str(clean)],
                                   capture_output=True, text=True)
            self.assertEqual(stock.returncode, 0, stock.stderr)
            rust = subprocess.run([sys.executable, str(CHECK), 'zhimi.airp.vb4', str(clean)],
                                  capture_output=True, text=True)
            self.assertEqual(rust.returncode, 1)
            self.assertIn('no miot_ext_ symbol', rust.stderr)
            polluted = subprocess.run([sys.executable, str(CHECK), 'zhimi.airp.rmb1', str(dirty)],
                                      capture_output=True, text=True)
            self.assertEqual(polluted.returncode, 1)
            self.assertIn('miot_ext_complete', polluted.stderr)
            self.assertIn('stm32_update_write', polluted.stderr)
            present = subprocess.run([sys.executable, str(CHECK), 'zhimi.airp.meb1', str(dirty)],
                                     capture_output=True, text=True)
            self.assertEqual(present.returncode, 0, present.stderr)


if __name__ == '__main__':
    unittest.main()
