"""Loopback miIO OTA of two locally test-signed robot builds, in disposable esp-emu guests."""

import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import closing, contextmanager
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import os
from pathlib import Path
import re
import socket
import sys
import tempfile
import threading

from sim.e2e.emu import identity, runtime, unit
from sim.rvc import run as rvc
from sim.rvc.amicro import Amicro
from tools import miio_lan, release_policy


@contextmanager
def serve(payload, interrupt):
    class Download(BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def do_GET(self):
            if self.path != "/test.ota":
                self.send_error(404)
                return
            self.server.downloads += 1
            self.send_response(200)
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            try:
                self.wfile.write(payload[: len(payload) // 2] if interrupt else payload)
            except (BrokenPipeError, ConnectionResetError):
                pass  # The guest rejects a downgrade after reading only the header.

    with ThreadingHTTPServer(("127.0.0.1", 0), Download) as server:
        server.downloads = 0
        worker = threading.Thread(target=server.serve_forever)
        worker.start()
        try:
            yield server
        finally:
            server.shutdown()
            worker.join()


def version(build):
    _, described = release_policy.app_descriptor(
        (build / f"{rvc.APP}.bin").read_bytes()
    )
    return described


def guest(work, a, b, port):
    flash, efuse = work / "test.flash", work / "test.efuse"
    unit.make_flash(
        bootloader=a / "bootloader/bootloader.bin",
        partitions=a / "partition_table/partition-table.bin",
        otadata=a / "ota_data_initial.bin",
        app=a / f"{rvc.APP}.bin",
        flash=flash,
        efuse=efuse,
        model=rvc.MODEL,
    )
    with flash.open("r+b") as output:
        output.seek(0x9000)
        output.write(rvc.ap_nvs())
    # Download mode enables HTTP from the guest gateway to the loopback server.
    # EspEmu applies the macOS sandbox to that child only, including after restart.
    esp = runtime.EspEmu(
        os.environ["ESP_EMU"],
        flash,
        efuse,
        a / f"{rvc.APP}.elf",
        miio_port=port,
        download=True,
    )
    if esp.command[:3] != ["/usr/bin/sandbox-exec", "-p", runtime._MAC_LOOPBACK]:
        raise RuntimeError("The OTA test needs the loopback sandbox")
    # The emulator uses the active application's ELF for its BLE hooks after a reset.
    esp.command.extend(["--elf", str(b / f"{rvc.APP}.elf")])
    return esp


def trial(work, a, b, scenario):
    offered = a if scenario == "same-version" else b
    payload = (offered / f"{rvc.APP}-ota.bin").read_bytes()
    port = runtime._free_port(socket.SOCK_DGRAM)
    esp = guest(work, a, b, port)
    peer = Amicro(idle=True, battery=84)
    boot_count = 0
    ticks = 0

    def advance():
        nonlocal ticks, peer, boot_count
        now = esp.now_ns / 1e9
        if peer and (poll := peer.tick(now)):
            esp.send(poll)
        esp.advance(25)
        ticks += 1
        data = esp.recv()
        count = esp.console.count(b"MJSTG1 reset=")
        if count != boot_count:
            boot_count = count
            peer = (
                None
                if scenario == "rollback" and count == 2
                else Amicro(idle=True, battery=84)
            )
        if peer and (reply := peer.feed(data, esp.now_ns / 1e9)):
            esp.send(reply)

    def wait(seconds, condition=lambda: False):
        for _ in range(seconds * 40):
            if condition():
                break
            advance()

    def rpc(method, args=None):
        def client():
            with closing(
                miio_lan.Unit(
                    "127.0.0.1",
                    bytes.fromhex(identity.SYNTHETIC_TOKEN),
                    port=port,
                    bind="127.0.0.1",
                )
            ) as lan:
                return lan.call(method, args)

        response = worker.submit(client)
        while not response.done():
            advance()
        return response.result()

    def check_info(expected, state):
        result = rpc("miIO.info", [])
        correct = result.get("fw_ver") == version(expected)
        boot = result.get("boot")
        print(
            f"t_ms={ticks * 25} boots={boot_count} version_ok={correct} expected={state} health_ok={boot == state}"
        )
        if not (correct and boot == state):
            raise AssertionError("Unexpected running application or boot status")

    def await_outcome():
        # Use the same 300-second transfer and 15-second quiesce budget as the
        # downloader, plus one final window for the signed app to start.
        for _ in range(32):
            wait(10, lambda: boot_count >= 2)
            if boot_count >= 2:
                break
            try:
                status = rpc("miIO.get_ota_state", [])
            except miio_lan.MiioError:
                if boot_count >= 2:  # A pending reply was lost at the reset.
                    break
                raise
            if status == ["failed"]:
                [progress] = rpc("miIO.get_ota_progress", [])
                print(
                    f"t_ms={ticks * 25} failed_before_reboot=True progress={progress}"
                )
                return progress
        if boot_count != 2:
            raise AssertionError("Candidate did not start")
        return None

    def install():
        result = rpc(
            "miIO.ota",
            {
                "app_url": f"http://10.0.2.1:{server.server_port}/test.ota",
                "install": 1,
                "file_md5": hashlib.md5(payload, usedforsecurity=False).hexdigest(),
            },
        )
        if result != ["ok"]:
            raise AssertionError("The guest did not accept the transfer")
        print(f"t_ms={ticks * 25} admitted=True")

    with (
        serve(payload, scenario == "interrupted") as server,
        esp,
        ThreadPoolExecutor(max_workers=1) as worker,
    ):
        try:
            wait(12)
            rpc("miIO.info", [])
            wait(2)
            check_info(a, "confirmed")
            install()
            progress = await_outcome()
            if scenario in ("downgrade", "interrupted", "same-version", "wrong-key"):
                if scenario in ("downgrade", "same-version") and progress != 0:
                    raise AssertionError("The non-increasing version was not rejected")
                if scenario == "wrong-key" and progress != 100:
                    raise AssertionError(
                        "Expected failure after receiving the complete payload"
                    )
                if scenario == "interrupted" and not (progress and 0 < progress < 100):
                    raise AssertionError("Expected an incomplete write")
                check_info(a, "confirmed")
                esp.reset()
                wait(12)
                check_info(a, "confirmed")
                expected_offsets = [0x10000, 0x10000]
            else:
                if progress is not None:
                    raise AssertionError("Update failed")
                wait(12)
                if scenario == "rollback":
                    check_info(b, "trial-local")
                    wait(65, lambda: boot_count > 2)
                    wait(12)
                    check_info(a, "confirmed")
                    expected_offsets = [0x10000, 0x170000, 0x10000]
                else:
                    check_info(b, "confirmed")
                    esp.reset()
                    wait(12)
                    check_info(b, "confirmed")
                    expected_offsets = [0x10000, 0x170000, 0x170000]
        finally:
            _, failures = rvc.diagnostics(esp.console)
            heap = re.findall(
                rb"RVC-MEM ble_off=[01] internal=[0-9]+ internal_min=([0-9]+)",
                esp.console,
            )
            stack = re.findall(
                rb"RVC-B9 stack_min robot=([0-9]+) miot_ascii=([0-9]+) CHIP=([0-9]+) wifi=([0-9]+)",
                esp.console,
            )
            if heap and stack:
                minima = [min(map(int, task)) for task in zip(*stack)]
                print(
                    f"internal_min={min(map(int, heap))} stack_min_robot_miot_chip_wifi={minima}"
                )
            offsets = [
                int(x, 16)
                for x in re.findall(
                    rb"Loaded app from partition at offset 0x([0-9a-fA-F]+)",
                    esp.console,
                )
            ]
            print(
                f"t_ms={ticks * 25} boots={boot_count} slots={offsets} downloads={server.downloads} faults={failures}"
            )
        if failures or offsets != expected_offsets or server.downloads != 1:
            raise AssertionError("Guest fault or unexpected boot path")
    print(f"PASS {scenario}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("a", type=Path, help="Older signed build directory")
    parser.add_argument(
        "b",
        type=Path,
        help="Newer test build signed by the same synthetic key (except --case wrong-key)",
    )
    cases = ["upgrade", "rollback", "downgrade", "interrupted", "same-version"]
    parser.add_argument("--case", choices=cases + ["wrong-key"])
    args = parser.parse_args()
    if sys.platform != "darwin":
        parser.error("The download fixture requires the macOS network sandbox")
    try:
        # Downgrade starts in B and offers A. The other cases start in A and offer B.
        for build in (args.a, args.b):
            rvc.check_layout(
                build / "partition_table/partition-table.bin", build / f"{rvc.APP}.bin"
            )
        for case in [args.case] if args.case else cases:
            print("case=" + case)
            with tempfile.TemporaryDirectory() as work:
                source, other = (
                    (args.b, args.a) if case == "downgrade" else (args.a, args.b)
                )
                trial(Path(work), source, other, case)
    except Exception as exc:
        # esp-emu and the RPC client can include full frames and console lines in exceptions.
        print("FAIL", type(exc).__name__)
        if isinstance(exc, miio_lan.MiioError) and isinstance(exc.code, int):
            print("miio_error", exc.code)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
