"""Size report parsing and slot budget arithmetic used by tools/verify-firmware.py."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import size_budget  # noqa: E402

REPORT = """
                            Memory Type Usage Summary
┏━━━━━━━━━━━━━━━━━━━━━━━┳━━━━━━━━━━━━━━┳━━━━━━━━━━┳━━━━━━━━━━━━━━━━┳━━━━━━━━━━━━━━━┓
┃ Memory Type/Section   ┃ Used [bytes] ┃ Used [%] ┃ Remain [bytes] ┃ Total [bytes] ┃
┡━━━━━━━━━━━━━━━━━━━━━━━╇━━━━━━━━━━━━━━╇━━━━━━━━━━╇━━━━━━━━━━━━━━━━╇━━━━━━━━━━━━━━━┩
│ Flash Code            │       945214 │    28.34 │        2390178 │       3335392 │
│    .text              │       945214 │    28.34 │                │               │
│ IRAM                  │       116619 │    88.97 │          14453 │        131072 │
│    .text              │       115591 │    88.19 │                │               │
│ DRAM                  │       114924 │    92.25 │           9656 │        124580 │
│    .bss               │        74856 │    60.09 │                │               │
└───────────────────────┴──────────────┴──────────┴────────────────┴───────────────┘
Total image size: 1350369 bytes (.bin may be padded larger)
"""


class SizeBudgetTest(unittest.TestCase):
    def test_reads_the_summary_table(self):
        self.assertEqual(size_budget.parse_size_summary(REPORT), {
            'raw_image_bytes': 1350369, 'static_dram_bytes': 114924, 'dram_bytes': 124580,
            'static_iram_bytes': 116619, 'iram_bytes': 131072})

    def test_ascii_table_borders_are_accepted(self):
        self.assertEqual(size_budget.parse_size_summary(REPORT.replace('│', '|'))['static_iram_bytes'], 116619)

    def test_missing_duplicate_or_malformed_figures_are_rejected(self):
        dram = next(line for line in REPORT.splitlines() if 'DRAM' in line)
        for broken in (REPORT.replace('IRAM', 'XRAM'), REPORT.replace('Total image size', 'Total'),
                       REPORT + dram + '\n', REPORT.replace('114924', 'many  '),
                       REPORT.replace('  124580', '     100'), REPORT + 'Total image size: 5 bytes\n'):
            with self.assertRaises(ValueError):
                size_budget.parse_size_summary(broken)

    def test_largest_signed_image_in_the_stock_slot(self):
        self.assertEqual(size_budget.largest_signed(), 1441780)
        self.assertEqual(size_budget.largest_signed(0x1e0000), 0x1e0000 - 12)
        self.assertEqual(size_budget.largest_signed(1441779), 1441780 - 0x10000)

    def test_headroom(self):
        self.assertEqual(size_budget.budget(1376244, 1350369), {
            'stock_slot_bytes': 0x160000, 'stock_slot_largest_signed_bytes': 1441780,
            'stock_slot_headroom_bytes': 65536, 'raw_growth_before_slot_limit_bytes': 91343,
            'raw_growth_before_next_step_bytes': 25807})
        for signed, raw in ((1376245, 1350369), (1376244, 1376244), (1376244, 0)):
            with self.assertRaises(ValueError):
                size_budget.budget(signed, raw)

    def test_slot_limit(self):
        size_budget.check_slot(1441780)
        size_budget.check_slot(0x160000)
        with self.assertRaisesRegex(ValueError, '196596 over'):
            size_budget.check_slot(1638388)

    def test_the_slot_is_the_stock_slot(self):
        self.assertEqual(size_budget.STOCK_SLOT_BYTES, 0x160000)
        with self.assertRaisesRegex(ValueError, '65524 over the 1441792-byte stock application slot'):
            size_budget.check_slot(0x170000 - 12)

    def test_linked_symbols_ignore_discarded_sections(self):
        text = """Discarded input sections

 .text._scanf_float
                0x00000000      0x3a4 libc_nano.a(libc_a-nano-vfscanf_float.o)
                0x00000000                _scanf_float

Linker script and memory map

 .text._printf_float
                0x400d1234      0x4a8 libc_nano.a(libc_a-nano-vfprintf_float.o)
                0x400d1234                _printf_float
                0x400d2000                _printf_float_helper
"""
        self.assertEqual(size_budget.linked_symbols(text, {'_printf_float', '_scanf_float'}), {'_printf_float'})
        with self.assertRaises(ValueError):
            size_budget.linked_symbols('no map here', {'_printf_float'})


if __name__ == '__main__':
    unittest.main()
