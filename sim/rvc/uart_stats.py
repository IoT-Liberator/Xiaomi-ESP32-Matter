"""Read the RVC UART counters over restricted MIIO loopback while Amicro polls the guest.

Run python3 -m sim.rvc.uart_stats --build DIR on a broker build with
RVC_UART_DIAGNOSTICS enabled. ESP_EMU and ESP_EMU_COSIM select the shared emulator.
"""

import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import closing
import os
from pathlib import Path
import socket
import sys
import tempfile
from threading import Thread
from types import SimpleNamespace
from unittest.mock import patch

from sim.e2e.emu import identity, runtime, unit
from sim.rvc.amicro import Amicro
from sim.rvc.run import APP, MODEL, ap_nvs, check_layout, diagnostics
from tools import miio_lan, rvc_uart_stats


def fixture(work, build):
    """Supply both synthetic images through FIFOs so no identity file survives a crash."""
    table, app = build / "partition_table/partition-table.bin", build / f"{APP}.bin"
    check_layout(table, app)
    flash, efuse = work / "flash.bin", work / "unit.efuse"

    def send(path, data):
        with path.open("wb") as stream:
            stream.write(data)

    # The shared builder takes paths and calls write_bytes on each output. Give both
    # streams independent writers because the emulator chooses which to read first.
    class PipePath(type(work)):
        def write_bytes(self, data):
            if self == flash:
                data = bytearray(data)
                data[0x9000:0xD000] = ap_nvs()
            os.mkfifo(self, 0o600)
            Thread(target=send, args=(self, data), daemon=True).start()
            return len(data)

    with patch.object(unit, "Path", PipePath):
        unit.make_flash(
            bootloader=build / "bootloader/bootloader.bin",
            partitions=table,
            otadata=build / "ota_data_initial.bin",
            app=app,
            flash=flash,
            efuse=efuse,
            model=MODEL,
        )
    return flash, efuse


def full_reports(peer):
    """Cover 23 readable values and the map report, 21 per wire line at most."""
    values = [f"{s} {p} {value}" for (s, p), value in peer.p.items()]
    values.append('7 1 "[]"')
    for start in range(0, len(values), 21):
        yield ("properties_changed " + " ".join(values[start : start + 21]) + "\r").encode("ascii")


def exercise(esp, client, peer, samples):
    def advance():
        poll = peer.tick(esp.now_ns / 1e9)
        if poll:
            esp.send(poll)
        esp.advance(25)
        response = peer.feed(esp.recv(), esp.now_ns / 1e9)
        if response:
            esp.send(response)

    def call(fn):
        # UDP waits on the worker. Keep the guest clock and UART running on this thread.
        pending = worker.submit(fn)
        while not pending.done():
            advance()
        return pending.result()

    # Unit computes request time from the hello reply. Advance it by virtual seconds,
    # leaving real socket deadlines and the rest of the Python runtime untouched.
    clock = SimpleNamespace(monotonic=lambda: esp.now_ns / 1e9)
    with ThreadPoolExecutor(max_workers=1) as worker, patch.object(miio_lan, "time", clock):
        while esp.now_ns < 12_000_000_000:
            advance()
        count = 0
        stage = "hello"
        try:
            call(client.hello)
            # The peer has already published its eight Matter values. Fill the
            # rest of the cache via UART, then update at capacity during the run.
            before = peer.acks
            for frame in full_reports(peer):
                esp.send(frame)
                for _ in range(4):
                    advance()
            print("full_report_acks", peer.acks - before)
            if peer.acks - before < 2:
                return False
            start = esp.now_ns
            stage = "rvc.get_uart_stats"
            for index in range(samples):
                due = start + index * rvc_uart_stats.INTERVAL_SECONDS * 1_000_000_000
                while esp.now_ns < due:
                    advance()
                row = call(lambda: rvc_uart_stats.sample(client))
                count += 1
                print(
                    f"sample={count} t_ms={esp.now_ns // 1_000_000}",
                    " ".join(f"{key}={value}" for key, value in row.items()),
                    flush=True,
                )
                if index == 0:
                    first = row
                if any(
                    row[key]
                    for key in (
                        "rx_errors",
                        "malformed",
                        "refused",
                        "abandoned",
                        "fifo_overflow",
                        "buffer_full",
                        "parity_errors",
                        "frame_errors",
                        "breaks",
                    )
                ):
                    return False
        except miio_lan.MiioError as error:
            code = error.code if type(error.code) is int else None
            print(
                f"stage={stage} samples={count}/{samples} code={code} timeout={str(error) == 'No answer'}"
            )
            return False
    return (
        count > 0
        and row["have"] == 0xFF
        and row["readback_seen"] == 1
        and all(row[k] > (0 if count == 1 else first[k]) for k in ("rx_lines", "tx_lines"))
    )


def run(build, samples):
    with tempfile.TemporaryDirectory() as work:
        flash, efuse = fixture(Path(work), build)
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
            probe.bind(("127.0.0.1", 0))
            port = probe.getsockname()[1]
        esp = runtime.EspEmu(
            os.environ["ESP_EMU"], flash, efuse, build / f"{APP}.elf", miio_port=port
        )
        if sys.platform == "darwin":
            esp.command[:0] = ["/usr/bin/sandbox-exec", "-p", runtime._MAC_LOOPBACK]
        peer = Amicro(idle=True, battery=84)
        with (
            esp,
            closing(
                miio_lan.Unit(
                    "127.0.0.1",
                    bytes.fromhex(identity.SYNTHETIC_TOKEN),
                    port=port,
                    bind="127.0.0.1",
                )
            ) as client,
        ):
            ok = exercise(esp, client, peer, samples)
        rows, bad = diagnostics(esp.console)
        boots = sum(" MJSTG1 reset=" in row for row in rows)
        print(
            f"interval_s={rvc_uart_stats.INTERVAL_SECONDS} boots={boots} gets={peer.gets} "
            f"reports={peer.reports} acks={peer.acks} sets={peer.sets} actions={peer.actions}"
        )
        for label in ("stack_min", "tick"):
            points = [row for row in rows if row.startswith("RVC-B9 " + label + " ")]
            if points:
                print(points[-1])
        print("failures:", ", ".join(bad) or "none")
        return ok and not bad and boots == 1 and peer.gets > 0 and peer.sets == peer.actions == 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", required=True, type=Path)
    parser.add_argument("--samples", type=int, default=90)
    args = parser.parse_args()
    try:
        return 0 if run(args.build, args.samples) else 1
    except Exception as exc:
        # Never echo the raw guest console or reply in an exception.
        print(f"UART statistics emulation failed ({type(exc).__name__})")
        return 1


if __name__ == "__main__":
    sys.exit(main())
