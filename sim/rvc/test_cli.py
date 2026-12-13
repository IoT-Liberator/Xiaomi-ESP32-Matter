"""Exercise the CLI against an in-memory serial adapter."""

import contextlib
import io
import sys
import types
import unittest
from unittest.mock import patch

from sim.rvc import __main__ as cli


class CliTests(unittest.TestCase):
    def test_serial_adapter_simulated(self):
        class Fake:
            in_waiting = 0
            dtr = rts = True

            def __init__(self, **kw):
                self.config = kw
                self.outputs = []
                self.inputs = iter(
                    [
                        b"",
                        b"down get_pro",
                        b"perties 2 4 2 5 2 6\r",
                        b"ok\r",
                        b"ok\r",
                        b"down action 6 1\r",
                        b"ok\r",
                    ]
                )

            def __enter__(self):
                return self

            def __exit__(self, *exc):
                self.closed = True

            def open(self):
                self.flags = (self.dtr, self.rts)

            def read(self, n):
                try:
                    return next(self.inputs)
                except StopIteration:
                    raise KeyboardInterrupt

            def write(self, data):
                self.outputs.append(data)

        inst = []

        def create(**kw):
            inst.append(Fake(**kw))
            return inst[-1]

        stream = io.StringIO()
        with (
            patch.dict(sys.modules, {"serial": types.SimpleNamespace(Serial=create)}),
            patch.object(sys, "argv", ["amicro.py", "--port", "FAKE", "--events", "--idle"]),
            patch.object(cli.time, "monotonic", side_effect=[0, 0.01, 0.02, 0.03, 0.5, 0.51, 0.52]),
            contextlib.redirect_stdout(stream),
        ):
            cli.main()
        port = inst[0]
        self.assertEqual(port.port, "FAKE")
        self.assertTrue(port.closed)
        self.assertEqual(port.flags, (False, False))
        self.assertEqual(
            [port.config[k] for k in ("baudrate", "bytesize", "parity", "stopbits")],
            [115200, 8, "N", 1],
        )
        self.assertEqual(port.outputs.count(b"get_down\r"), 2)
        self.assertIn(b"result 6 1 0\r", port.outputs)
        self.assertIn("identify=1", stream.getvalue())
        self.assertIn("ESP > down action 6 1", stream.getvalue())
        self.assertNotIn("down get_properties", stream.getvalue())

    def test_demo_does_not_start_after_refusal(self):
        stream = io.StringIO()
        with (
            patch.object(sys, "argv", ["amicro.py", "--demo", "--idle", "--reject-mode"]),
            contextlib.redirect_stdout(stream),
        ):
            cli.main()
        self.assertIn("MCU > result 2 4 -4003", stream.getvalue())
        self.assertIn("1s Idle mode=1", stream.getvalue())
        self.assertNotIn("ESP > down action", stream.getvalue())
