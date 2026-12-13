"""The local reader accepts only the firmware's numeric diagnostic fields."""

from unittest import TestCase
from unittest.mock import Mock

from tools.rvc_uart_stats import FIELDS, sample


class UartStatsReader(TestCase):
    def test_numeric_fields_only(self):
        unit = Mock()
        snapshot = dict.fromkeys(FIELDS, 0)
        snapshot.update(age_ms=-1, rx_lines=91)
        unit.call.return_value = dict(snapshot, wire="private text")
        self.assertEqual(sample(unit), snapshot)
        unit.call.assert_called_once_with("rvc.get_uart_stats", [])

    def test_watchdog_fields(self):
        unit = Mock()
        report = dict.fromkeys(FIELDS, 0)
        report.update(reset_reason=4, wdt_tasks=3, wdt_timeout_ms=10000, wdt_age_ms=10004)
        unit.call.return_value = dict(report, wire="not a diagnostic")
        self.assertEqual(sample(unit), report)
        for bad in (None, "UART", True):
            unit.call.return_value = dict(report, wdt_tasks=bad)
            with self.assertRaises(ValueError):
                sample(unit)
        del report["wdt_timeout_ms"]
        unit.call.return_value = report
        with self.assertRaises(ValueError):
            sample(unit)

    def test_invalid_reply(self):
        unit = Mock()
        for bad in [
            None,
            {},
            [],
            dict.fromkeys(FIELDS, "text"),
            dict.fromkeys(FIELDS, False),
        ]:
            unit.call.return_value = bad
            with self.assertRaises(ValueError):
                sample(unit)
