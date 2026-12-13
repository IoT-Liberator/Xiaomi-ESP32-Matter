"""One local, unbound virtual RVC. Probe the actual compiled dispatcher without a cloud account."""

import argparse
import os
import re
import socket
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from contextlib import closing
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

from sim.e2e.emu import identity, runtime
from sim.rvc.amicro import Amicro, BATTERY, STATE, CHARGE
from sim.rvc.run import APP, console_messages, diagnostics
from sim.rvc.uart_stats import fixture
from tools import miio_lan, rvc_uart_stats


def run(work, build, control, ota, stats, late_mcu=False):
    flash, efuse = fixture(work, build)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]
    esp = runtime.EspEmu(os.environ["ESP_EMU"], flash, efuse, build / f"{APP}.elf", miio_port=port)
    if sys.platform == "darwin":
        esp.command[:0] = ["/usr/bin/sandbox-exec", "-p", runtime._MAC_LOOPBACK]
    if "restrict=yes" not in esp.command[esp.command.index("--net") + 1]:
        raise RuntimeError("expected restricted loopback")
    mcu = Amicro(idle=True, battery=84)

    attached = not late_mcu

    def advance():
        if not attached:
            esp.advance(25)
            return
        q = mcu.tick(esp.now_ns / 1e9)
        if q:
            esp.send(q)
        esp.advance(25)
        q = mcu.feed(esp.recv(), esp.now_ns / 1e9)
        if q:
            esp.send(q)

    def step(ms):
        end = esp.now_ns + ms * 10**6
        while esp.now_ns < end:
            advance()

    def task(fn):
        job = pool.submit(fn)
        while not job.done():
            advance()
        return job.result()

    def call(method, params=None):
        return task(lambda: client.call(method, [] if params is None else params))

    def absent(method, params=None):
        try:
            call(method, params)
        except miio_lan.MiioError as error:
            return error.code == -32601
        return False

    def batch(addresses):
        params = [dict(siid=s, piid=i, did=str(n)) for n, (s, i) in enumerate(addresses)]
        response = call("get_properties", params)
        if len(response) != len(params):
            return False
        for req, row in zip(params, response):
            if any(row[key] != req[key] for key in ("siid", "piid", "did")) or row["code"] != 0:
                return False
            key = row["siid"], row["piid"]
            expected = mcu.p[key]
            if key in ((4, 1), (12, 2)):
                expected = bool(expected)
            if type(row["value"]) is not type(expected) or row["value"] != expected:
                print("unexpected_value_at", key)
                return False
        return True

    client = miio_lan.Unit(
        "127.0.0.1",
        bytes.fromhex(identity.SYNTHETIC_TOKEN),
        port=port,
        bind="127.0.0.1",
    )
    clock = SimpleNamespace(monotonic=lambda: esp.now_ns / 1e9)
    checks = {}

    def note(name, value):
        checks[name] = value
        print(name, value, "t_ms", esp.now_ns // 10**6)

    with (
        esp,
        closing(client),
        patch.object(miio_lan, "time", clock),
        ThreadPoolExecutor(max_workers=1) as pool,
    ):
        step(12000)
        note("link", b"RVC-B9 got_ipv4" in esp.console)
        task(client.hello)
        info = call("miIO.info")
        note(
            "profile",
            info.get("model") == "mijia.vacuum.v2"
            and not set(info).intersection({"token", "ssid", "mac", "serial", "uid"}),
        )
        note(
            "normal_setup_read",
            task(lambda: miio_lan.onboarding(client)).get("commissioned") is False,
        )
        if late_mcu:
            start = esp.now_ns
            missing = call("get_properties", [{"siid": 2, "piid": 1}])
            elapsed = (esp.now_ns - start) // 1_000_000
            print("blank_uart_virtual_ms", elapsed)
            note("missing_mcu", missing[0]["code"] == -4004 and "value" not in missing[0])
            attached = True
            step(1200)
            note("live_after_poll", batch(((9, 1),)) and mcu.gets > 0)
        ids = list(mcu.p)
        note("15_props", batch(ids[:15]))
        note("8_props", batch(ids[15:]))
        inputs = [dict(siid=2, piid=4, value=3)]
        locate = dict(siid=6, aiid=1)
        if control:
            mcu.reject_mode = True
            note(
                "refusal",
                call("set_properties", inputs)[0]["code"] == -4003 and mcu.actions == 0,
            )
            mcu.reject_mode = False
            settings = {
                (2, 4): 3,
                (2, 5): 1,
                (2, 6): 3,
                (4, 1): False,
                (4, 2): 55,
                (12, 1): 3,
                (12, 2): True,
            }
            changes = [dict(siid=s, piid=i, value=v) for (s, i), v in settings.items()]
            accepted = call("set_properties", changes)
            note(
                "settings",
                len(accepted) == len(changes)
                and all(item["code"] == 0 for item in accepted)
                and all(mcu.p[key] == v for key, v in settings.items())
                and batch(settings),
            )
            note("identify", call("action", locate)["code"] == 0 and mcu.identifies == 1)
        else:
            note(
                "readonly",
                absent("set_properties", inputs)
                and absent("action", locate)
                and mcu.sets == mcu.actions == 0,
            )
        # In a read-only build the virtual buttons initiate transitions. With
        # control enabled, verify both the action reaching Amicro and the report
        # coming back over UART before reading the property again over MIIO.
        transitions = [(2, 1, 2), (2, 2, 3)]
        if control:
            transitions.append((2, 1, 2))
        transitions.extend([(13, 1, 6), (0, 0, 5)])
        for index, (siid, aiid, status) in enumerate(transitions):
            if control and siid:
                accepted = call("action", {"siid": siid, "aiid": aiid, "in": []})
                note(f"action_{index}", accepted["code"] == 0 and mcu.p[STATE] == status)
            else:
                mcu.change(status, int(status == 5))
            step(1200)
            note(f"state_{index}_{status}", batch((STATE, CHARGE, BATTERY)))
        if ota:
            note(
                "ota_idle",
                call("miIO.get_ota_state") == ["idle"] and call("miIO.get_ota_progress") == [0],
            )
        else:
            note("ota_excluded", absent("miIO.get_ota_state"))
        note("no_mcu_update", absent("mcu.get_update"))
        if stats:
            esp.send(b"event_occured 7 2\r")
            step(1000)
            d = task(lambda: rvc_uart_stats.sample(client))
            note(
                "stats",
                d["have"] == 255 and d["rx_errors"] == 0 and d["events"] == 1 and d["reports"] >= 5,
            )
        else:
            note("no_diagnostics", absent("rvc.get_uart_stats"))
        step(14000)
    rows, bad = diagnostics(esp.console)
    for prefix in ("stack_min ", "tick ", "miot "):
        filtered = [r for r in rows if r.startswith("RVC-B9 " + prefix)]
        if filtered:
            print(filtered[-1])
    messages = console_messages(esp.console).splitlines()
    for pattern in (
        rb"RVC-MEM ble_off=[01] internal=\d+ internal_min=\d+ largest=\d+",
        rb"RVC-UART rx=\d+ tx=\d+ polls=\d+ fifo=\d+ full=\d+ parity=\d+ frame=\d+ break=\d+",
    ):
        reports = [r for r in messages if re.fullmatch(pattern, r)]
        if reports:
            print(reports[-1].decode("ascii"))
    print("errors", bad, "passed", sum(checks.values()), "of", len(checks))
    print("gets", mcu.gets, "sets", mcu.sets, "actions", mcu.actions, "acks", mcu.acks)
    return all(checks.values()) and not bad


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, required=True)
    for flag in ("control", "ota", "stats"):
        parser.add_argument(
            "--" + flag, action="store_true", help=f"expect a build with {flag} enabled"
        )
    parser.add_argument(
        "--late-mcu",
        action="store_true",
        help="start with an empty UART, then attach simulated Amicro",
    )
    args = parser.parse_args()
    try:
        with tempfile.TemporaryDirectory() as work:
            raise SystemExit(
                0
                if run(Path(work), args.build, args.control, args.ota, args.stats, args.late_mcu)
                else 1
            )
    except miio_lan.MiioError as error:
        print(
            "miio_failure",
            error.code if type(error.code) is int else None,
            "timeout",
            str(error) == "No answer",
        )
        raise SystemExit(1)
    except Exception as error:
        print("failed", type(error).__name__)
        raise SystemExit(1)
