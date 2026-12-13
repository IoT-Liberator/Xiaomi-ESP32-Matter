"""Firmware sources must not use conversions the size-reduced formatter prints wrongly."""
import importlib.util
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

TOOL = Path(__file__).resolve().parents[1] / 'tools/check-printf-formats.py'
spec = importlib.util.spec_from_file_location('check_printf_formats', TOOL)
check = importlib.util.module_from_spec(spec)
spec.loader.exec_module(check)


class PrintfFormatTest(unittest.TestCase):
    def test_unsupported_conversions_are_found(self):
        for line in ('snprintf(b, n, "%llu", v);', 'snprintf(b, n, "%lld", v);', 'printf("%016llx", v);',
                     'printf("%-8.3lli|", v);', 'printf("%zu", n);', 'printf("%zd", n);', 'printf("%hhu", c);',
                     'printf("%02hhx", c);', 'printf("%jd", m);', 'printf("%td", d);', 'printf("%qd", q);',
                     'printf("%*lld", w, v);', 'printf("%.*llu", p, v);', 'printf("%1$s", s);',
                     'sscanf(s, "%llu", &v);', 'printf("%" PRIu64, v);', 'printf("%" PRId64 "\\n", v);',
                     'printf("%" PRIx64, v);', 'printf("%" PRIuMAX, v);', 'printf("%" PRIu8, v);',
                     'printf("%" PRIuLEAST64, v);', 'printf("%" PRIdFAST64, v);', 'sscanf(s, "%" SCNu64, &v);'):
            self.assertEqual(len(check.findings(line)), 1, line)

    def test_supported_conversions_pass(self):
        for line in ('printf("%u %d %lu %ld %hu %hd %x %lX %s %c %p", a);', 'printf("%04d-%02d", y, m);',
                     'printf("%.1f %1.15g %lg %Lf", f);', 'printf("%" PRIu32 " %" PRIx16 " %" PRIuPTR, a);',
                     'printf("100%% done, 5%z");', 'printf("%*s|%-10.3s", w, s, t);', 'value = total % ll;',
                     'ratio = a %zd;', 'slot = index % zones; left = n % total;', '/* %ll alone is not a conversion */',
                     'printf("%s", "a") % jd;'):
            self.assertEqual(check.findings(line), [], line)

    def test_line_numbers(self):
        self.assertEqual(check.findings('int a;\nprintf("%llu", v);\n'), [(2, '%llu')])

    def test_firmware_sources_are_clean(self):
        paths = list(check.firmware_sources())
        self.assertGreater(len(paths), 80)
        names = {path.name for path in paths}
        self.assertTrue({'decimal64.h', 'miot_uart.c', 'xiaomi_rpc.cpp', 'miot_ext.c', 'time_sntp.c'} <= names)
        self.assertNotIn('test_time_sntp.c', names)
        for path in paths:
            self.assertEqual(check.findings(path.read_text()), [], str(path))

    def test_command_exit_status(self):
        with tempfile.TemporaryDirectory() as tmp:
            bad = Path(tmp) / 'bad.c'
            bad.write_text('void f(void) { printf("%llu", 1ull); }\n')
            self.assertNotEqual(subprocess.run([sys.executable, str(TOOL), str(bad)], capture_output=True).returncode, 0)
        self.assertEqual(subprocess.run([sys.executable, str(TOOL)], capture_output=True).returncode, 0)


if __name__ == '__main__':
    unittest.main()
