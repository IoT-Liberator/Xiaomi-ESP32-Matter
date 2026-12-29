"""Invoke the portable setup vectors through the 3H emulator's CHIP provider."""

from contextlib import redirect_stdout
import sys

from sim.purifiers.check_descriptors import PROFILES, expect, structure
from .build import vectors
from .run import CooperativePair, TLVReader, decode

STATUS = {"Success": 0, "UnsupportedAccess": 0x7E, "InvalidCommand": 0x85, "ConstraintError": 0x87}


def accepted(settings, command, fields):
    """Update only the intended settings. All other reported fields must stay unchanged."""
    if command == 0:
        settings[1][fields[0]] = fields
    elif command == 1:
        settings[2].update(fields)
    elif command == 2:
        settings[16] = fields
    elif command == 3:
        # The portable cases add, delete and finally restore the same rule.
        settings[32] = [] if fields[1] is None else [fields]
    elif command == 4:
        settings[33] = fields
    away, night = settings[2][0], settings[2][1]
    settings[3] = settings[1][1 if away else 2 if night else 0]


def verify(console, expected):
    if b"Guru Meditation" in console or b"TOPO_ERR" in console:
        raise AssertionError("CHIP command probe failed")
    invocations, reports, current, privileges = [], [], {}, []
    for line in console.splitlines():
        if line.startswith(b"OPManage "):
            privileges.append(int(line.split()[1]))
        elif line.startswith(b"OPInvoke "):
            invocations.append(tuple(map(int, line.split()[1:])))
        elif line.startswith(b"TOPO "):
            ep, cluster, attr, value = decode(line)
            expect("profile path", (ep, cluster), (1, PROFILES["cluster"]))
            current[attr] = value
        elif line == b"TOPO_END":
            reports.append(current)
            current = {}
    cases = list(vectors())
    expect("Manage metadata", privileges, [0x1F])
    expect("Invoke statuses", invocations,
           [(cmd, int(group), STATUS[status]) for cmd, group, status, _ in cases])
    expect("report count", len(reports), 1 + len(cases))
    expect("settings at boot", reports[0], expected)
    for index, (cmd, _, status, raw) in enumerate(cases, 1):
        if status == "Success":
            accepted(expected, cmd, TLVReader(raw).get()["Any"])
        expect(f"settings after Invoke {index}", reports[index], expected)


def main():
    defaults = PROFILES["defaults"]
    expected = {1: list(map(structure, defaults["assignments"])), 2: structure(defaults["context"]),
                3: structure(defaults["selected"]), 16: structure(defaults["particle_response"]),
                32: defaults["rules"], 33: structure(defaults["startup"])}
    with CooperativePair() as pair, redirect_stdout(sys.stderr):
        pair.start_pair("mb3")
        pair.run_ms(23000)
        first = bytes(pair.esp.console)
        verify(first, expected)
        # Clear Away and restore Night. The stored rule and all other settings survive.
        accepted(expected, 1, {0: False})
        pair.esp32_restarts()
        pair.run_ms(28000)
        verify(bytes(pair.esp.console).removeprefix(first), expected)
    print(f"PASS mb3 {len(list(vectors()))} Invokes per boot, Manage metadata, group rejection, "
          "configuration readback, startup policies and NVS persistence")


if __name__ == "__main__":
    main()
