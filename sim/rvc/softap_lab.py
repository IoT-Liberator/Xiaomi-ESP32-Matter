"""Radio and broker regression in esp-emu. All networks and associations are synthetic."""

import argparse
import os
from pathlib import Path
import re
import sys
import tempfile

from sim.e2e.emu import runtime, unit
from sim.rvc.run import APP, MODEL, ap_nvs, check_layout, console_messages, diagnostics

MARKERS = re.compile(
    rb"RVC-LAB (ap_started|peer_joined|peer_addressed|candidate_staged|ap_stopped|station_committed|refused|reverted)"
    rb"|RVC-B9 (got_ipv4|matter_ep1|MJSTG1 reset)"
)
SESSION_MARKERS = re.compile(
    rb"^RVC-B9 (got_ipv4|matter_ep1|MJSTG1 reset)\b"
    rb"|^(?:[DIWE] \(\d+\) rvc: )?(?:SoftAP UDP (ready|unavailable)"
    rb"|SESSION-LAB (settings|joined|bound|begun|encoded|received|authorized|ack|"
    rb"staged|left|committed|reverted|refused|declined|failure))\r?$",
    re.MULTILINE,
)


def markers(console, pattern=MARKERS):
    return [
        match[match.lastindex].decode("ascii") for match in pattern.finditer(console)
    ]


def ordered(items, expected):
    rest = iter(items)
    return all(step in rest for step in expected)


def session_verdict(case, first, after):
    """The provider's ACK proves delivery. Only the broker can commit a station."""
    phases = (first, after) if case in ("handoff", "interrupted") else (first,)
    for phase in phases:
        if phase.count("MJSTG1 reset") != 1 or "matter_ep1" not in phase:
            return False
        if {"unavailable", "failure", "refused", "declined"}.intersection(phase):
            return False
    station = {"MJSTG1 reset", "matter_ep1", "got_ipv4"}
    if case == "configured":
        return set(first) == station

    # The firmware emits "ready" only on the AP address-assignment event,
    # once both SO_BINDTODEVICE and the IP/port bind have succeeded.
    ap = ["settings", "joined", "ready"]
    offer = ["bound", "begun", "encoded", "authorized", "staged", "left"]
    if not ordered(first, ap + offer) or any(first.count(m) != 1 for m in offer):
        return False
    if case == "interrupted":
        # Reset can cut off the reply. A rebooted provider waits before its
        # next offer, leaving a window to observe the empty station.
        return (
            ordered(after, ap)
            and set(after) == {"MJSTG1 reset", "matter_ep1", *ap}
            and not {"committed", "got_ipv4", "reverted"}.intersection(first)
        )
    if not ordered(first, ["encoded", "received", "ack"]) or first.count("ack") != 1:
        return False
    if case == "rollback":
        return ordered(first, ["left", "reverted", *ap]) and not {
            "committed",
            "got_ipv4",
        }.intersection(first)
    return (
        ordered(first, ["left", "committed"])
        and first.count("committed") == first.count("settings") == 1
        and "got_ipv4" in first
        and "reverted" not in first
        and set(after) == station
    )


def session_minima(clean):
    minima = {}
    for line in clean.splitlines():
        if not line.startswith(
            (b"RVC-B9 stack_min ", b"RVC-MEM ble_off=")
        ) and not re.fullmatch(
            rb"(?:[DIWE] \(\d+\) rvc: )?SESSION-LAB (?:chip|client)_stack=\d+", line
        ):
            continue
        for name, value in re.findall(
            rb"\b(chip_stack|client_stack|internal_min|CHIP|robot|miot_ascii|wifi)=(\d+)\b",
            line,
        ):
            key = name.decode("ascii")
            minima[key] = min(minima.get(key, int(value)), int(value))
    return minima


def run_session(esp, case):
    def observe(seconds, start=0, stop_at_close=False):
        steps = int(seconds * 4)
        for _ in range(steps):
            esp.advance(250)
            esp.recv()  # No MCU peer is attached.
            if stop_at_close and b"SESSION-LAB left" in esp.console[start:]:
                break
        clean = console_messages(bytes(esp.console[start:]))
        events = markers(clean, SESSION_MARKERS)
        # Only known markers and numeric diagnostics leave the guest.
        print(case, events, "min_bytes", session_minima(clean), flush=True)
        return events

    first = observe(
        55 if case == "rollback" else 22, stop_at_close=case == "interrupted"
    )
    after = []
    if case in ("handoff", "interrupted"):
        start = len(esp.console)
        esp.reset()
        after = observe(17 if case == "handoff" else 3.5, start)
    _, errors = diagnostics(bytes(esp.console))
    if errors:
        print(case, "firmware errors", errors)
        return False
    return session_verdict(case, first, after)


def run(build, case, *, session=False):
    table = build / "partition_table/partition-table.bin"
    app = build / f"{APP}.bin"
    check_layout(table, app)
    if session and b"SESSION-LAB settings" not in app.read_bytes():
        raise ValueError("The session provider is missing from this build")
    with tempfile.TemporaryDirectory() as work:
        flash, efuse = Path(work) / "flash.bin", Path(work) / "unit.efuse"
        unit.make_flash(
            bootloader=build / "bootloader/bootloader.bin",
            partitions=table,
            otadata=build / "ota_data_initial.bin",
            app=app,
            flash=flash,
            efuse=efuse,
            model=MODEL,
            ssid=unit.SSID if case == "configured" else "",
            password=unit.PASSWORD if case == "configured" else "",
        )
        with flash.open("r+b") as out:
            out.seek(0x9000)
            out.write(ap_nvs())
        esp = runtime.EspEmu(
            os.environ["ESP_EMU"],
            flash,
            efuse,
            build / f"{APP}.elf",
            ssid=(
                "unavailable-test-network"
                if case in ("rollback", "interrupted")
                else unit.SSID
            ),
        )
        esp.command.extend(["--wifi-fw-ap-password", ""])
        if sys.platform == "darwin":
            esp.command[:0] = ["/usr/bin/sandbox-exec", "-p", runtime._MAC_LOOPBACK]
        with esp:
            if session:
                return run_session(esp, case)
            try:
                for _ in range(50 if case == "rollback" else 20):
                    esp.advance(1000)
                    if case == "interrupted" and "ap_stopped" in markers(esp.console):
                        break
            except ConnectionError:
                _, errors = diagnostics(bytes(esp.console))
                print(case, "clock stopped", esp.now_ns, markers(esp.console), errors)
                return False
            first = markers(esp.console)
            print(case, "boot", first, flush=True)
            after = []
            if (
                case == "handoff" and "station_committed" in first
            ) or case == "interrupted":
                start = len(esp.console)
                esp.reset()
                for _ in range(15):
                    esp.advance(1000)
                after = markers(esp.console[start:])
                print(case, "restart", after, flush=True)
        _, errors = diagnostics(bytes(esp.console))
        if errors or first.count("MJSTG1 reset") != 1 or "matter_ep1" not in first:
            print("unexpected boot or firmware error", errors)
            return False
        if case == "configured":
            return "got_ipv4" in first and "ap_started" not in first
        seq = [
            "ap_started",
            "peer_joined",
            "peer_addressed",
            "candidate_staged",
            "ap_stopped",
        ]
        if not ordered(first, seq) or first.count("candidate_staged") != 1:
            return False
        if case == "interrupted":
            # Kill a prepared station before association. A fresh AP on the
            # second boot proves that neither the network nor the owner won.
            return (
                "station_committed" not in first + after
                and "got_ipv4" not in first + after
                and after.count("MJSTG1 reset") == 1
                and ordered(after, ["MJSTG1 reset", *seq])
            )
        if case == "rollback":
            return (
                ordered(
                    first,
                    seq + ["reverted", "ap_started", "peer_joined", "peer_addressed"],
                )
                and "station_committed" not in first
                and "got_ipv4" not in first
            )
        return (
            ordered(first, seq + ["station_committed"])
            and "got_ipv4" in first
            and first.count("ap_started") == 1
            and after.count("MJSTG1 reset") == 1
            and "got_ipv4" in after
            and "ap_started" not in after
            and "station_committed" not in after
        )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", required=True, type=Path)
    parser.add_argument(
        "--session",
        action="store_true",
        help="Exercise the in-guest UDP client and session_provider.cpp instead of RVC_SOFTAP_LAB",
    )
    cases = ("handoff", "rollback", "interrupted", "configured")
    parser.add_argument("--case", choices=cases)
    args = parser.parse_args()
    try:
        outcomes = {
            case: run(args.build, case, session=args.session)
            for case in ([args.case] if args.case else cases)
        }
    except Exception as exc:
        # The runtime may include raw guest output in an exception message.
        print(f"SoftAP emulation failed ({type(exc).__name__})")
        return 1
    print(
        "MJSTG1 SoftAP session lab" if args.session else "MJSTG1 SoftAP radio lab",
        outcomes,
    )
    return 0 if all(outcomes.values()) else 1


if __name__ == "__main__":
    sys.exit(main())
