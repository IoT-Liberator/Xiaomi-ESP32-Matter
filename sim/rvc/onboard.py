"""Exercise the isolated onboard Amicro fixture in esp-emu with the external UART silent."""

import argparse
import os
from pathlib import Path
import re
import sys
import tempfile

from sim.e2e.emu import runtime
from sim.rvc.run import APP, diagnostics
from sim.rvc.uart_stats import fixture


def run(build):
    with tempfile.TemporaryDirectory() as work:
        flash, efuse = fixture(Path(work), build)
        esp = runtime.EspEmu(os.environ["ESP_EMU"], flash, efuse, build / f"{APP}.elf")
        if sys.platform == "darwin":
            esp.command[:0] = ["/usr/bin/sandbox-exec", "-p", runtime._MAC_LOOPBACK]
        with esp:
            external = 0
            for _ in range(25):
                esp.advance(1000)
                external += len(esp.recv())
        rows, errors = diagnostics(esp.console)
        reads = [r for r in rows if r.startswith("RVC-B9 miot ")]
        for label in ("stack_min", "tick", "miot"):
            samples = [r for r in rows if r.startswith("RVC-B9 " + label + " ")]
            if samples:
                print(samples[-1])
        checks = {
            "isolated_peer": b"RVC-LAB synthetic_amicro uart1=off" in esp.console,
            "no_uart_tx": external == 0,
            "one_boot": sum(" MJSTG1 reset=" in r for r in rows) == 1,
            "readback": bool(reads)
            and bool(
                re.search(
                    r"have=0xff queue=\d+ readback=1 abandoned=0 rx_err=0$", reads[-1]
                )
            ),
            "station": "RVC-B9 got_ipv4" in rows,
        }
        print("onboard", checks, "external_bytes", external, "errors", errors)
        return all(checks.values()) and not errors


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", required=True, type=Path)
    try:
        sys.exit(0 if run(parser.parse_args().build) else 1)
    except Exception as exc:
        print(f"Onboard peer simulation failed ({type(exc).__name__})")
        sys.exit(1)
