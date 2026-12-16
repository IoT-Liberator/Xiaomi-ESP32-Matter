"""Run an MJSTG1 firmware image with a synthetic MCU through the shared esp-emu API."""

import argparse
import hashlib
import os
from pathlib import Path
import re
import struct
import tempfile
import zlib

from .amicro import Amicro, BATTERY

APP = "robot_rvc_matter"
MODEL = "mijia.vacuum.v2"
# Public fixture strings for the emulator's own AP only. The two length bytes
# are spaces and this fixture's CRC is printable, so --inject is byte-exact.
J1_AP = dict(
    ssid="synthetic-rvc-000000000000000001", password="synthetic-esp-emu-fixture".ljust(32, "-")
)
# Virtual tenths of a second and synthetic sensor/button input (status, charging, battery).
CHANGES = {
    140: (2, 0, 84),
    230: (3, 0, 84),
    310: (2, 0, 84),
    420: (6, 0, 84),
    520: (5, 1, 84),
    610: (5, 2, 100),
}
BATCHES = {
    "ESP > down get_properties 2 4 2 5 2 6",
    "ESP > down get_properties 2 1 2 2 3 1 3 2 16 1",
}
# Never emit the raw console. Only numeric diagnostics for this bench build are expected.
SAMPLE = re.compile(
    rb"RVC-B[4-9] (?:MJSTG1 reset=\d+|station_empty|uart_ready|ble_advertising=[01]"
    rb"|uart_(?:accepted|rejected)|sta_connected=[01]|got_ipv[46]|dnssd_window=[01]"
    rb"|fabric_committed|station_saved=[01]|station_restored|commissioning_complete"
    rb"|(?:entry|nvs|storage|uart1|wifi_sta|matter_ep1|tick) t_ms=\d+ heap=\d+ min=\d+ largest=\d+"
    rb"|stack_min robot=-?\d+ miot_ascii=-?\d+ CHIP=-?\d+ wifi=-?\d+"
    rb"|miot have=0x[0-9a-f]+ queue=\d+ readback=\d+ abandoned=\d+ rx_err=\d+)"
)


def j1_frame():
    """ROM CRC32 over header and the public virtual AP fixture."""
    ssid, password = J1_AP["ssid"].encode("ascii"), J1_AP["password"].encode("ascii")
    payload = b"RVC4" + bytes([len(ssid), len(password)]) + ssid + password
    return (payload + struct.pack("<I", zlib.crc32(payload))).decode("ascii")


def j1_verdict(variant, rows):
    prefix = f"RVC-{variant} "
    own = [r[len(prefix) :] for r in rows if r.startswith(prefix)]
    uart = [r for r in own if r.startswith("uart_")]
    after = own[own.index("uart_accepted") + 1 :] if "uart_accepted" in own else []
    # The IP and STA callbacks can arrive in either order. The firmware opens
    # or retains the window once the station has both association and an IP.
    return {
        "j1": uart == ["uart_ready", "uart_accepted"],
        "station": "sta_connected=1" in after and any(r in after for r in ("got_ipv4", "got_ipv6")),
        "window": "dnssd_window=1" in after,
        "uncommissioned": not any(
            r in own for r in ("fabric_committed", "station_saved=1", "commissioning_complete")
        ),
    }


def ap_nvs():
    """ESP-IDF NVS v2 fixture with only nvs.net80211 / opmode (u8) = 2."""
    nvs = bytearray(b"\xff" * 0x4000)
    struct.pack_into("<IIB", nvs, 0, 0xFFFFFFFE, 0, 0xFE)  # active page, sequence 0, v2
    struct.pack_into("<I", nvs, 28, zlib.crc32(nvs[4:28], 0xFFFFFFFF))
    nvs[32] = 0xFA  # First two entries written, remaining bitmap erased.
    for index, (name, value) in enumerate(((b"nvs.net80211", 1), (b"opmode", 2))):
        off = 64 + 32 * index
        struct.pack_into("<BBBB4x16sB", nvs, off, index, 1, 1, 0xFF, name, value)
        crc = zlib.crc32(nvs[off : off + 4] + nvs[off + 8 : off + 32], 0xFFFFFFFF)
        struct.pack_into("<I", nvs, off + 4, crc)
    return bytes(nvs)


def check_layout(table, app):
    """The shared make_flash uses fixed offsets. Only run with the robot's stock slots."""
    # ESP-IDF appends the signature after the 0xC00-byte descriptor area.
    # Preserve the whole signed file for make_flash.
    entries = {}
    for magic, kind, subtype, offset, size, _, _ in struct.iter_unpack(
        "<HBBII16sI", table.read_bytes()[:0xC00]
    ):
        if magic != 0x50AA:
            break
        entries[kind, subtype] = (offset, size)
    expected = {
        (1, 2): (0x9000, 0x4000),
        (1, 0): (0xD000, 0x2000),
        (0, 0x10): (0x10000, 0x160000),
        (0, 0x11): (0x170000, 0x160000),
    }
    if not expected.items() <= entries.items():
        raise ValueError("Unexpected NVS, OTA data or application layout")
    image = app.read_bytes()
    if len(image) > expected[0, 0x10][1]:
        raise ValueError("Application exceeds stock OTA slot")
    print(f"app_bytes={len(image)} sha256={hashlib.sha256(image).hexdigest()}")


def console_messages(console):
    """Strip ESP-IDF formatting. Callers must still allowlist the entire message."""
    clean = re.sub(rb"\x1b\[[0-9;]*m", b"", console)
    return re.sub(rb"(?m)^[DIWE] \(\d+\) [\w.-]+: (?=RVC-)", b"", clean)


def diagnostics(console):
    clean = console_messages(console)
    rows = [line.decode() for line in clean.splitlines() if SAMPLE.fullmatch(line)]
    failures = (
        "guru meditation",
        "assert failed",
        "abort() was called",
        "stack overflow",
        "esp_error_check failed",
        "uart1_failed",
        "matter_start_failed",
        "station_restore_failed",
        "factory_failed",
    )
    lower = clean.lower()
    bad = [m for m in failures if m.encode() in lower]
    if re.search(rb"esp_wifi_start[^\r\n]*?fail", lower):
        bad.append("esp_wifi_start failed")
    if re.search(rb"(?:task_wdt|task watchdog)[^\r\n]*?triggered", lower):
        bad.append("task_wdt triggered")
    return rows, bad


def exercise(esp, peer):
    """Simulated inputs model button/sensor reports. No controller or actuation."""
    observed = set()
    reports = []

    def trace(line):
        if line in BATCHES or line == "ESP > error":
            observed.add(line)
        if line.startswith("MCU > properties_changed "):
            fields = list(map(int, line.split()[3:]))
            state = {(s, p): value for s, p, value in zip(fields[::3], fields[1::3], fields[2::3])}
            reports.append((state[2, 1], state[3, 2], state[3, 1]))
            print(f"{esp.now_ns // 1000000}ms {peer.summary()}")

    peer.trace = trace
    esp.advance(2000)
    for step in range(20, 720):
        if step in CHANGES:
            status, charging, peer.p[BATTERY] = CHANGES[step]
            peer.change(status, charging)
        poll = peer.tick(step / 10)
        if poll:
            esp.send(poll)
        esp.advance(100)
        reply = peer.feed(esp.recv(), (step + 1) / 10)
        if reply:
            esp.send(reply)
    esp.advance(200)
    reply = peer.feed(esp.recv(), 72.2)
    if reply:
        esp.send(reply)
        esp.advance(200)
        peer.feed(esp.recv(), 72.4)
    return observed, reports


def verdict(variant, peer, frames, reports, rows, bad, *, broker=False):
    prefix = f"RVC-{variant} "
    own = [r[len(prefix) :] for r in rows if r.startswith(prefix)]
    bench = ("uart_ready", "wifi_sta ", "station_empty")
    fields = (
        *(("entry ", "storage ", "uart1 ") if broker else bench),
        "matter_ep1 ",
        "tick ",
        "stack_min ",
    )
    # A periodic poll can be queued when the diagnostic tick samples the broker.
    queue_ok = any(
        re.fullmatch(r"miot have=0xff queue=[01] readback=1 abandoned=0 rx_err=0", r)
        for r in own
    )
    return {
        "profile": not broker or not any(r.startswith(("uart_", "station_empty", "wifi_sta ")) for r in own),
        "one_boot": sum(r.startswith("MJSTG1 reset=") for r in own) == 1 and not bad,
        "diagnostics": all(any(r.startswith(field) for r in own) for field in fields) and queue_ok,
        "batches": BATCHES <= frames,
        "telemetry": reports == [(1, 0, 84), *CHANGES.values()],
        "acks": peer.acks == peer.gets + peer.reports and "ESP > error" not in frames,
        "no_commands": peer.sets == peer.actions == peer.version_requests == 0,
    }


def run(build, variant, j1=False, *, broker=False):
    from sim.e2e.emu import runtime, unit

    table = build / "partition_table/partition-table.bin"
    app = build / f"{APP}.bin"
    check_layout(table, app)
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
        )
        with flash.open("r+b") as out:
            out.seek(0x9000)
            out.write(ap_nvs())
        peer = Amicro(battery=84, idle=True)
        esp = runtime.EspEmu(
            os.environ["ESP_EMU"], flash, efuse, build / f"{APP}.elf", **(J1_AP if j1 else {})
        )
        if j1:
            esp.command.extend(
                [
                    "--console",
                    "uart0",
                    "--inject-on",
                    f"RVC-{variant} uart_ready",
                    "--inject",
                    j1_frame(),
                ]
            )
        if not any("restrict=yes" in arg for arg in esp.command) or any(
            "hostfwd" in arg for arg in esp.command
        ):
            raise RuntimeError("Expected restricted emulation")
        try:
            with esp:
                frames, reports = exercise(esp, peer)
        finally:
            rows, bad = diagnostics(bytes(esp.console))
            for row in rows:
                print(row)
            print("failures:", ", ".join(bad) or "none")
            print(
                f"gets={peer.gets} reports={peer.reports} acks={peer.acks} sets={peer.sets} actions={peer.actions}"
            )
        checks = verdict(variant, peer, frames, reports, rows, bad, broker=broker)
        if j1:
            checks.update(j1_verdict(variant, rows))
        print(" ".join(f"{key}={value}" for key, value in checks.items()))
        return 0 if all(checks.values()) else 1


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, required=True, help="ESP-IDF robot build directory")
    parser.add_argument("--variant", required=True, choices=("B4", "B5", "B6", "B7", "B8", "B9"))
    profile = parser.add_mutually_exclusive_group()
    profile.add_argument("--broker", action="store_true", help="expect the shared production broker without J1")
    profile.add_argument(
        "--j1",
        action="store_true",
        help="stage the public virtual AP on UART0 while running Amicro",
    )
    args = parser.parse_args()
    try:
        return run(args.build, args.variant, args.j1, broker=args.broker)
    except Exception as exc:
        # EspEmu exceptions can contain the final bytes of the application console.
        print(f"RVC simulation failed ({type(exc).__name__})")
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
