"""Run the synthetic Amicro peer in a scripted demo or on a selected MCU UART."""

import argparse
import time

from .amicro import Amicro


def drive(mcu, port):
    last = None
    while True:
        chunk = port.read(port.in_waiting or 1)
        now = time.monotonic()
        if chunk:
            reply = mcu.feed(chunk, now)
            if reply:
                port.write(reply)
        poll = mcu.tick(now)
        if poll:
            port.write(poll)
        state = mcu.summary()
        if state != last:
            print(state, flush=True)
            last = state


def demo(mcu):
    """Exercise the peer with a scripted sequence of ESP responses."""
    mcu.trace = print
    commands = [
        (0, "get_properties 2 4 2 5 2 6"),
        (0.5, "get_properties 2 1 2 2 3 1 3 2 16 1"),
        (1, "set_properties 2 4 3"),
        (1.5, "action 2 1"),
        (2, "action 2 2"),
        (2.5, "action 2 1"),
        (3, "action 13 1"),
        (3 + mcu.return_s, "none"),
    ]
    for now, frame in commands:
        if not mcu.tick(now):
            continue
        response = mcu.feed(("down " + frame + "\r").encode(), now)
        refused = response.startswith(b"result 2 4 -")
        while response:
            response = mcu.feed(b"ok\r", now)
        print(f"{now:g}s {mcu.summary()}")
        if refused:
            break


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--demo", action="store_true")
    mode.add_argument("--port", help="MCU UART adapter on T4/T5 (J1 is the console)")
    parser.add_argument("--trace", action="store_true", help="numeric MIIO frames")
    parser.add_argument("--events", action="store_true", help="show state changes, SET and ACTION")
    parser.add_argument("--idle", action="store_true", help="start undocked")
    parser.add_argument("--mop", action="store_true")
    parser.add_argument("--battery", type=int, default=75)
    parser.add_argument("--return-s", type=float, default=12)
    parser.add_argument("--reject-mode", action="store_true", help="simulate a refused SET 2.4")
    args = parser.parse_args()
    if args.battery not in range(101):
        parser.error("battery is a percentage from 0 to 100")
    mcu = Amicro(
        battery=args.battery,
        mop=args.mop,
        idle=args.idle,
        return_s=args.return_s,
        reject_mode=args.reject_mode,
    )
    if args.demo:
        return demo(mcu)
    import serial

    if args.trace:
        mcu.trace = lambda s: print(s, flush=True)
    elif args.events:

        def events(s):
            if s.startswith(("ESP > down action ", "ESP > down set_properties ")):
                print(s, flush=True)

        mcu.trace = events
    with serial.Serial(
        port=None, baudrate=115200, bytesize=8, parity="N", stopbits=1, timeout=0.02
    ) as port:
        port.dtr = port.rts = False
        port.port = args.port
        port.open()
        print("Amicro UART 115200 8N1", flush=True)
        try:
            drive(mcu, port)
        except KeyboardInterrupt:
            print(
                f"get_down={mcu.polls} GET={mcu.gets} SET={mcu.sets} ACTION={mcu.actions} "
                f"reports={mcu.reports} ok={mcu.acks}"
            )


if __name__ == "__main__":
    main()
