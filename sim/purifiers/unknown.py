"""The image for all five purifiers, when the original settings do not name the right model.

The controller's own `model` line decides: the unit stores it, restarts once and stays with it.
"""

import argparse
from contextlib import closing
import os
from pathlib import Path
import socket
import sys
import tempfile

from sim.e2e.emu import identity, runtime, unit
from sim.purifiers.peer import Peer, PRODUCTS, application_name
from sim.purifiers.run import Failure, check, exercise
from tools import miio_lan

BOOT = b"Loaded app from partition at offset "


def run(work, build, settings, profile):
    files = {key: build / name for key, name in unit.BUILD_FILES.items()}
    app = application_name(profile, "all")
    files["app"] = build / f"{app}.bin"
    flash, efuse = work / "flash.bin", work / "unit.efuse"
    unit.make_flash(**files, flash=flash, efuse=efuse, model=settings)
    port = runtime._free_port(socket.SOCK_DGRAM)
    esp = runtime.EspEmu(os.environ["ESP_EMU"], flash, efuse, build / f"{app}.elf", miio_port=port)
    if sys.platform == "darwin":
        esp.command[:0] = ["/usr/bin/sandbox-exec", "-p", runtime._MAC_LOOPBACK]
    with esp:
        esp.advance(5000)
        unknown = settings not in {product.model for product in PRODUCTS.values()}
        # An unknown model is asked for on a poll. A wrong one is corrected when the controller
        # starts: it repeats its line until it reads `ok`, which this image never says to it.
        name = f"model {PRODUCTS[profile].model}"
        line, replies, buffer = "get_down" if unknown else name, set(), b""
        for _ in range(15000 // 300):
            esp.send(line.encode() + b"\r")
            esp.advance(300)
            buffer += esp.recv()
            *lines, buffer = buffer.split(b"\r")
            replies.update(text.decode("ascii", "replace") for text in lines)
            if "down MIIO_model_req" in replies:
                line = name
            if esp.console.count(BOOT) > 1:
                break
        check(esp.console.count(BOOT) == 2, "one restart after the controller named its model")
        allowed = {"down none", "down MIIO_model_req", "error"} if unknown else {"error"}
        check(replies and replies <= allowed, "nothing was asked of a controller not known yet")
        esp.recv()
        peer = Peer(profile)
        if unknown:
            # No LAN token is taken from settings of another device: the UART alone is watched.
            esp.advance(5000)
            for _ in range(9000 // 25):
                poll = peer.tick(esp.now_ns // 1_000_000)
                if poll:
                    esp.send(poll)
                esp.advance(25)
                answer = peer.feed(esp.recv(), esp.now_ns // 1_000_000)
                if answer:
                    esp.send(answer)
            check(
                {peer.power, peer.mode, peer.pm, peer.product.favorite} <= peer.read_ids,
                "ESP polled model-specific addresses",
            )
        else:
            with closing(
                miio_lan.Unit("127.0.0.1", bytes.fromhex(identity.SYNTHETIC_TOKEN), port=port,
                              timeout=60, bind="127.0.0.1")
            ) as client:
                exercise(esp, peer, client)
        check(b"Matter start failed" not in esp.console, "Matter started")
        check(esp.console.count(BOOT) == 2, "no further restart")
    print("PASS", settings, "to", profile)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", required=True, type=Path)
    parser.add_argument("--settings", required=True, help="the model in the original settings")
    parser.add_argument("--profile", required=True, choices=PRODUCTS, help="the controller")
    args = parser.parse_args()
    try:
        with tempfile.TemporaryDirectory() as work:
            run(Path(work), args.build, args.settings, args.profile)
    except (Failure, OSError, RuntimeError, ValueError, KeyError, miio_lan.MiioError) as exc:
        print("FAIL", args.settings, args.profile, exc if isinstance(exc, Failure) else type(exc).__name__)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
