"""Run one real ESP32 purifier image with a synthetic MCU on loopback."""

import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import closing
import os
from pathlib import Path
import socket
import sys
import tempfile
from types import SimpleNamespace
from unittest.mock import patch

from sim.e2e.emu import discovery, identity, runtime, unit
from sim.purifiers.peer import Peer, PRODUCTS, startup
from tools import miio_lan


class Failure(Exception):
    """Only include test labels in diagnostics, never the guest console."""


def check(ok, label):
    if not ok:
        raise Failure(label)
    print("PASS", label, flush=True)


def exercise(esp, peer, client):
    def advance():
        poll = peer.tick(esp.now_ns // 1_000_000)
        if poll:
            esp.send(poll)
        esp.advance(25)
        response = peer.feed(esp.recv(), esp.now_ns // 1_000_000)
        if response:
            esp.send(response)

    def call(method, params=None):
        task = worker.submit(client.call, method, params or [])
        while not task.done():
            advance()
        return task.result()

    def props(method, values):
        req = [dict(siid=s, piid=p, did=str(i)) for i, (s, p) in enumerate(values)]
        if method == "set_properties":
            for item, value in zip(req, values.values()):
                item["value"] = value
        try:
            reply = call(method, req)
        except miio_lan.MiioError as error:
            raise Failure(f"{method} returned {error.code}") from None
        if not isinstance(reply, list) or len(reply) != len(req):
            raise Failure("batch size")
        for sent, row in zip(req, reply):
            if any(row.get(k) != sent[k] for k in ("siid", "piid", "did")):
                raise Failure("property correlation")
        return reply

    def read(expected):
        rows = props("get_properties", expected)
        for key, row in zip(expected, rows):
            value = row.get("value")
            if (
                row["code"]
                or type(value) is not type(expected[key])
                or value != expected[key]
            ):
                raise Failure(f"readback {key}")

    # The controller is connected after the virtual UART is ready.
    esp.advance(5000)
    for _ in range(9000 // 25):
        advance()
    check(peer.announced == len(startup(peer.profile)), "model handshake")
    check(peer.reports > 0, "MIIO report acknowledged")
    check(
        {peer.power, peer.mode, peer.pm, peer.product.favorite} <= peer.read_ids,
        "ESP polled model-specific addresses",
    )
    check({(91, 1), (91, 2)} <= peer.read_ids, "extension version and capabilities")

    # The caller waits for the UDP answer while this thread keeps UART and
    # virtual time moving. Only miIO timestamp generation uses guest time.
    clock = SimpleNamespace(monotonic=lambda: esp.now_ns / 1e9)
    with (
        ThreadPoolExecutor(max_workers=1) as worker,
        patch.object(miio_lan, "time", clock),
    ):
        info = call("miIO.info")
        check(
            info["model"] == peer.product.model and info.get("mcu_fw_ver") == "0900",
            "miIO LAN model and controller version",
        )
        keys = list(peer.values)
        for offset in range(0, len(keys), 8):
            read({k: peer.values[k] for k in keys[offset : offset + 8]})
        check(True, "typed sensor and control reads")
        if peer.profile != "mb3":
            try:
                call("mcu.get_update")
            except miio_lan.MiioError as error:
                check(error.code == -32601, "3H MCU update RPC excluded")
            else:
                raise Failure("unexpected MCU update RPC")
            missing = props("get_properties", sorted(peer.filters))
            check(
                all(row["code"] == -4004 and "value" not in row for row in missing),
                "unavailable filter counters",
            )
        settings = {
            peer.power: True,
            peer.mode: 2,
            peer.product.favorite: peer.product.levels - 1,
            peer.buzzer: False,
            peer.light: 2,
            peer.lock: True,
        }
        if peer.profile != "za1":
            settings[peer.manual] = 3

        def write_and_read(values):
            rows = props("set_properties", values)
            check(
                all(row["code"] == 0 for row in rows)
                and values.keys() <= peer.written
                and all(peer.values[k] == v for k, v in values.items()),
                "LAN writes reached MCU",
            )
            read(values)

        write_and_read(settings)
        check(True, "LAN readback after writes")
        if peer.profile != "mb3":
            auxiliary = {
                "meb1": {(15, 1): 2, (2, 6): True, (2, 7): True},
                "mb5": {(14, 1): 2, (2, 6): True},
                "vb4": {(14, 1): 2, (2, 6): True},
                "za1": {(16, 1): 2, (15, 13): False},
            }
            write_and_read(auxiliary[peer.profile])
            check(True, "auxiliary controls and display units")
        if peer.aliases:
            read({k: peer.values[canonical] for k, canonical in peer.aliases.items()})
            check(True, "profile aliases")
        if peer.profile != "mb3":
            invalid = {peer.product.favorite: peer.product.levels}
            if peer.profile == "za1":
                invalid[peer.mode] = 3
            reply = props("set_properties", invalid)
            check(
                all(row["code"] == -4005 for row in reply),
                "unsupported settings rejected",
            )
            read(settings)
        request = {"siid": 2 if peer.modern else 8, "aiid": 1, "in": []}
        action = call("action", request)
        if peer.profile == "za1":
            check(
                action["code"] == -4003 and peer.values[peer.power],
                "no Smartmi toggle action",
            )
        else:
            check(
                action["code"] == 0
                and peer.actions == 1
                and not peer.values[peer.power],
                "profile toggle action",
            )
            read({peer.power: False})
    print(
        f"UART gets={peer.gets} sets={peer.sets} actions={peer.actions} reports={peer.reports}"
    )


def run(work, build, profile):
    product = PRODUCTS[profile]
    app = "airpurifier_3h_matter" if profile == "mb3" else f"airpurifier_{profile}_sim"
    files = {key: build / name for key, name in unit.BUILD_FILES.items()}
    files["app"] = build / f"{app}.bin"
    flash, efuse = work / "flash.bin", work / "unit.efuse"
    unit.make_flash(**files, flash=flash, efuse=efuse, model=product.model)
    miio_port = runtime._free_port(socket.SOCK_DGRAM)
    esp = runtime.EspEmu(
        os.environ["ESP_EMU"],
        flash,
        efuse,
        build / f"{app}.elf",
        miio_port=miio_port,
    )
    slot = esp.command.index("--net") + 1
    if "restrict=yes" not in esp.command[slot]:
        raise Failure("expected restricted network")
    if sys.platform == "darwin":
        esp.command[:0] = ["/usr/bin/sandbox-exec", "-p", runtime._MAC_LOOPBACK]
    with (
        esp,
        closing(
            miio_lan.Unit(
                "127.0.0.1",
                bytes.fromhex(identity.SYNTHETIC_TOKEN),
                port=miio_port,
                timeout=60,  # Host seconds, as in the paired simulation.
                bind="127.0.0.1",
            )
        ) as client,
    ):
        exercise(esp, Peer(profile), client)
        failures = (
            b"Guru Meditation",
            b"Brownout detector was triggered",
            b"assert failed:",
            b"Matter start failed",
            b"UART1 init failed",
            b"Stack canary watchpoint triggered",
            b"stack overflow",
        )
        check(
            esp.emu.poll() is None and not any(m in esp.console for m in failures),
            "running without observed panic",
        )
    # Use one UDP forward per emulator. A fresh guest observes both BLE and
    # DNS-SD while the first one exercises LAN and the external UART.
    name = discovery.run(
        build, False, 0, model=product.model, purifier_name=product.name, app=app
    )
    check(name is not None, "Matter BLE name and DNS-SD device name/type")
    print("PASS", profile, product.model)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", required=True, type=Path)
    parser.add_argument("--profile", required=True, choices=PRODUCTS)
    args = parser.parse_args()
    try:
        with tempfile.TemporaryDirectory() as work:
            run(Path(work), args.build, args.profile)
    except Failure as exc:
        print("FAIL", args.profile, exc)
        return 1
    except (OSError, RuntimeError, ValueError, KeyError, miio_lan.MiioError) as exc:
        # Some transport errors include raw guest output.
        print("FAIL", args.profile, type(exc).__name__)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
