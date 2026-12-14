"""Check commissionable Matter discovery with a virtual BLE controller and Wi-Fi station.

Run from the repository root in the esp-emu Python environment:
    python -B -m sim.e2e.emu.discovery --build BUILD_DIR --units 3
Add --robot for MJSTG1. No MCU, real radio, account or commissioning is involved.
"""

import argparse
import asyncio
import os
from pathlib import Path
import socket
import struct
import sys
import tempfile

from . import identity, runtime, unit

SERVICE = (b"_matterc", b"_udp", b"local")
ROBOT = "mijia.vacuum.v2"
DEFAULT_PURIFIER = "Mi Air Purifier 3H"


def expected(robot, discriminator, purifier_name=DEFAULT_PURIFIER):
    if robot:
        return b"Mi Robot Vacuum-Mop Essential", b"116"
    return f"{purifier_name}-{discriminator:04d}".encode("ascii"), b"45"


def ble_verdict(data, response, robot, purifier_name=DEFAULT_PURIFIER):
    """Match the 12-bit discriminator in Matter service data to the complete local name."""
    while data:
        size = data[0]
        if not size or size >= len(data):
            break
        if size >= 11 and data[1:4] == b"\x16\xf6\xff":
            discriminator = int.from_bytes(data[5:7], "little") & 0xFFF
            name, _ = expected(robot, discriminator, purifier_name)
            complete = bytes((len(name) + 1, 0x09)) + name
            return discriminator, response == complete
        data = data[size + 1 :]
    return None, False


def controller(result, robot, purifier_name):
    # Keep Bumble optional for the host-only tests.
    from . import ble_controller

    class Observer(ble_controller.Controller):
        def on_hci_le_set_advertising_enable_command(self, command):
            reply = super().on_hci_le_set_advertising_enable_command(command)
            if command.advertising_enable and reply.status == 0:
                adv = self.le_legacy_advertiser
                disc, valid = ble_verdict(
                    adv.advertising_data, adv.scan_response_data, robot, purifier_name
                )
                # The synthetic discriminator stays inside the temporary fixture.
                with result.open("ab") as output:
                    output.write(
                        struct.pack("<h?", -1 if disc is None else disc, valid)
                    )
            return reply

    asyncio.run(ble_controller.main(0, controller_class=Observer))


def dns_name(packet, start):
    """Decode a DNS name, following backward compression pointers."""
    labels = []
    end = None
    pos = start
    while True:
        length = packet[pos]
        pos += 1
        if length == 0:
            return tuple(labels), end or pos
        if length & 0xC0 == 0xC0:
            target = ((length & 63) << 8) | packet[pos]
            if target >= start:
                raise ValueError("invalid DNS compression pointer")
            end = end or pos + 1
            start = pos = target
        elif length <= 63:
            labels.append(packet[pos : pos + length].lower())
            pos += length
        else:
            raise ValueError("invalid DNS label")


def commissionable_txt(packet):
    """Only take TXT belonging to an active _matterc._udp PTR in the reply."""
    _, flags, questions, answers, authority, extra = struct.unpack_from("!6H", packet)
    if not flags & 0x8000 or flags & 0xF:
        return []
    pos = 12
    for _ in range(questions):
        _, pos = dns_name(packet, pos)
        pos += 4
    instances = set()
    records = {}
    for _ in range(answers + authority + extra):
        owner, pos = dns_name(packet, pos)
        kind, cls, ttl, size = struct.unpack_from("!HHIH", packet, pos)
        start = pos + 10
        pos = start + size
        if pos > len(packet):
            raise ValueError("truncated DNS record")
        if not ttl or cls & 0x7FFF != 1:
            continue
        if kind == 12 and owner == SERVICE:
            target, end = dns_name(packet, start)
            if end == pos and target[1:] == SERVICE:
                instances.add(target)
        if kind == 16 and owner[1:] == SERVICE:
            values = {}
            while start < pos:
                length = packet[start]
                start += 1
                if start + length > pos:
                    raise ValueError("truncated TXT string")
                key, _, value = packet[start : start + length].partition(b"=")
                if key in (b"DN", b"DT", b"D", b"CM"):
                    values[key] = value
                start += length
            records[owner] = values
    return [records[name] for name in instances if name in records]


def query(esp, port):
    # A legacy unicast query over the guest's loopback forward. Never bind to
    # a host multicast interface and never browse operational _matter._tcp.
    name = b"".join(bytes((len(part),)) + part for part in SERVICE) + b"\0"
    message = (
        struct.pack("!6H", 0x1674, 0, 1, 0, 0, 0)
        + name
        + struct.pack("!HH", 12, 0x8001)
    )
    records = []
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.bind(("127.0.0.1", 0))
        sock.connect(("127.0.0.1", port))
        sock.setblocking(False)
        sock.send(message)
        for _ in range(12):
            esp.advance(250)
            esp.recv()
        try:
            while True:
                records.extend(commissionable_txt(sock.recv(16384)))
        except BlockingIOError:
            return records


def verdict(ble, records, robot, purifier_name=DEFAULT_PURIFIER):
    disc = ble[0][0] if ble else -1
    name, device_type = expected(robot, disc, purifier_name)
    active = [r for r in records if r.get(b"CM") in (b"1", b"2")]
    return {
        "matter_service": disc >= 0 and all(d == disc for d, _ in ble),
        "complete_name": bool(ble) and all(ok for _, ok in ble),
        "commissionable": bool(active),
        "same_discriminator": bool(active)
        and all(r.get(b"D") == str(disc).encode() for r in active),
        "DN": bool(active) and all(r.get(b"DN") == name for r in active),
        "DT": bool(active) and all(r.get(b"DT") == device_type for r in active),
    }


def run(
    build,
    robot,
    index,
    *,
    model=identity.MODEL,
    purifier_name=DEFAULT_PURIFIER,
    app=None,
):
    with tempfile.TemporaryDirectory() as work:
        root = Path(work)
        flash, efuse, result = root / "flash.bin", root / "unit.efuse", root / "hci"
        mac = (int.from_bytes(identity.SYNTHETIC_MAC, "big") + index).to_bytes(6, "big")
        efuses = identity.efuse_image(mac=mac, did=identity.SYNTHETIC_DID + index)
        files = dict(unit.BUILD_FILES)
        if robot:
            files["app"] = "robot_rvc_matter.bin"
        elif app:
            files["app"] = f"{app}.bin"
        unit.make_flash(
            **{key: build / file for key, file in files.items()},
            flash=flash,
            efuse=efuse,
            efuse_bytes=efuses,
            model=ROBOT if robot else model,
        )
        observer = [
            sys.executable,
            "-B",
            "-m",
            "sim.e2e.emu.discovery",
            "--controller",
            str(result),
        ]
        if robot:
            observer.append("--robot")
        else:
            observer.extend(["--controller-purifier-name", purifier_name])
        esp = runtime.EspEmu(
            os.environ["ESP_EMU"],
            flash,
            efuse,
            (build / files["app"]).with_suffix(".elf"),
            ble_controller=observer,
        )
        slot = esp.command.index("--net") + 1
        port = runtime._free_port(socket.SOCK_DGRAM)
        esp.command[slot] += f",hostfwd=udp:127.0.0.1:{port}-:5353"
        if sys.platform == "darwin":
            esp.command[:0] = [
                "/usr/bin/sandbox-exec",
                "-p",
                runtime._MAC_LOOPBACK
                + '(deny network-outbound (remote udp "localhost:53"))'
                + '(deny network-outbound (remote tcp "localhost:53"))',
            ]
        with esp:
            for _ in range(48):
                esp.advance(250)
                esp.recv()
            records = query(esp, port)
        ble = (
            list(struct.iter_unpack("<h?", result.read_bytes()))
            if result.exists()
            else []
        )
        checks = verdict(ble, records, robot, purifier_name)
        print(
            "unit",
            index + 1,
            "HCI",
            len(ble),
            "TXT",
            len(records),
            "DN_bytes",
            [len(r.get(b"DN", b"")) for r in records],
            "DT_present",
            [b"DT" in r for r in records],
            checks,
            flush=True,
        )
        return (
            expected(robot, ble[0][0], purifier_name)[0]
            if all(checks.values())
            else None
        )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--build", type=Path)
    source.add_argument("--controller", type=Path, help=argparse.SUPPRESS)
    parser.add_argument("--robot", action="store_true")
    parser.add_argument(
        "--controller-purifier-name", default=DEFAULT_PURIFIER, help=argparse.SUPPRESS
    )
    parser.add_argument("--units", type=int, default=1)
    args = parser.parse_args()
    if args.controller:
        controller(args.controller, args.robot, args.controller_purifier_name)
        return 0
    if args.units < 1:
        parser.error("--units must be positive")
    try:
        names = [run(args.build, args.robot, i) for i in range(args.units)]
    except (OSError, RuntimeError, IndexError, ValueError, struct.error) as error:
        # Some runtime exceptions include guest logs.
        print("discovery failed", type(error).__name__)
        return 1
    print(
        "verified",
        sum(name is not None for name in names),
        "distinct_names",
        len(set(names) - {None}),
    )
    return int(None in names)


if __name__ == "__main__":
    sys.exit(main())
