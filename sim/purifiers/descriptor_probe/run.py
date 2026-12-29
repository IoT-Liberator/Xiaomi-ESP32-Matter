"""Read local Matter reports in esp-emu with the cooperative controller on CortexSim."""

import argparse
from contextlib import redirect_stdout
import os
from pathlib import Path
import sys

from sim.cortexsim.test_cooperative import CooperativePair
from sim.cortexsim.test_paired import BOARDS, particle_sample
from sim.purifiers.peer import PRODUCTS

# The SDK's pure Python TLV package needs no native controller or fabric.
chip = Path(os.environ["ESP_MATTER_PATH"]) / "connectedhomeip/connectedhomeip"
sys.path.append(str(chip / "src/controller/python/matter"))
from tlv import TLVReader


def capture(profile, h44):
    with CooperativePair() as pair:
        pair.start_pair(profile)
        if h44:
            pair.miio_call("set_properties", [{"did": "power", "siid": 2, "piid": 1, "value": True}])
            pair.mcu.set("pm_period_ms", 0)
            # Same restart window as sim.cortexsim.test_particles.
            for _ in range(200):
                pair.mcu.send(BOARDS[profile][2], particle_sample(index=39))
                pair.run_ms(1000)
                if pair.esp.console.count(b"TOPO_END") == 2:
                    break
        else:
            pair.run_ms(24000)
        return bytes(pair.esp.console)


def decode(line):
    report, = TLVReader(bytes.fromhex(line[5:].decode("ascii"))).get()["Any"]
    data = report[1]
    path = data[1]  # AttributePathIB fields 2, 3 and 4
    return path[2], path[3], path[4], data[2]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--profile", required=True, choices=PRODUCTS)
    parser.add_argument("--h44", action="store_true", help="Drive the 4 Pro particle UART through rediscovery")
    args = parser.parse_args()
    if args.h44 and args.profile != "vb4":
        parser.error("--h44 uses the 4 Pro fixture")
    with redirect_stdout(sys.stderr):
        console = capture(args.profile, args.h44)

    print("PROFILE", args.profile)
    for line in console.splitlines():
        if line.startswith(b"TOPO "):
            ep, cluster, attr, value = decode(line)
            print("ATTR", ep, hex(cluster), attr, repr(value))
        elif line == b"TOPO_END":
            print("TOPO_END")
        elif line.startswith(b"TOPO_ERR "):
            raise RuntimeError(line.decode("ascii"))
    if b"Guru Meditation" in console or console.splitlines().count(b"TOPO_END") != (2 if args.h44 else 1):
        raise RuntimeError("The simulated device failed to complete the expected snapshots")


if __name__ == "__main__":
    main()
