#!/usr/bin/env python3
"""Ask one unit for its Matter onboarding payload over MIIO LAN and print it.

A reference client for the firmware's `matter.get_onboarding` method (docs/MIIO_LAN.md), which
exists on units that drew their own factory record (stock partition layout). The unit answers
only a request encrypted and authenticated with its own LAN token.

It contacts exactly the address given on the command line, with exactly the token given there,
and nothing else: no discovery, no broadcast, no default address. What it prints is the unit's
commissioning secret: whoever has it and reaches the unit can commission it while a
commissioning window is open.

    tools/matter-onboarding.py --address 192.168.1.50 --token 00112233445566778899aabbccddeeff

With --reset it asks the unit for a new passcode, discriminator and verifier instead
(`matter.reset_onboarding`): it reads the current payload, sends its manual code as the
confirmation, waits for the unit to restart and draw the new values, and prints the new payload.
A commissioned unit refuses unless --keep-fabrics is given; its fabrics stay in either case.

Standard library only; the protocol is in tools/miio_lan.py.
"""
import argparse
import json
from pathlib import Path
import socket
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from miio_lan import (PORT, MiioError, Unit, await_onboarding, grouped, onboarding,  # noqa: E402
                      reset_onboarding)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--address', required=True, help='IPv4 address of the unit; nothing else is contacted')
    parser.add_argument('--token', required=True, help="the unit's LAN token, 32 hexadecimal digits")
    parser.add_argument('--port', type=int, default=PORT, help=argparse.SUPPRESS)
    parser.add_argument('--timeout', type=float, default=3.0, help='seconds to wait for each answer')
    parser.add_argument('--json', action='store_true', help='print the answer as JSON')
    parser.add_argument('--reset', action='store_true',
                        help='replace the payload: a new passcode, discriminator and verifier, after a restart')
    parser.add_argument('--keep-fabrics', action='store_true',
                        help='with --reset on a commissioned unit: go on; its fabrics stay and keep working')
    parser.add_argument('--wait', type=float, default=180.0,
                        help='with --reset: seconds to wait for the unit to come back (default 180)')
    args = parser.parse_args(argv)
    if args.keep_fabrics and not args.reset:
        parser.error('--keep-fabrics belongs to --reset')
    try:
        token = bytes.fromhex(args.token)
        socket.inet_aton(args.address)
        if len(token) != 16 or args.address.count('.') != 3:
            raise ValueError
    except (ValueError, OSError):
        parser.error('Give one IPv4 address and a token of 32 hexadecimal digits')
    unit = Unit(args.address, token, args.port, args.timeout)
    try:
        result = onboarding(unit)
        if args.reset:
            answer = reset_onboarding(unit, result, args.keep_fabrics)
            print(f'The unit restarts in {answer["restart"]} s and draws a new code; the old one opens nothing more.'
                  f' Its {answer.get("fabrics", 0)} fabric(s) stay.', file=sys.stderr)
            result = await_onboarding(lambda: Unit(args.address, token, args.port, args.timeout), result,
                                      answer['restart'], args.wait)
    except MiioError as error:
        hint = ''
        if 'keep_fabrics' in str(error):
            hint = ' (the unit is commissioned: --keep-fabrics goes on, and its fabrics stay)'
        elif 'Method not implemented' in str(error):
            hint = ' (the unit has no payload to give: only units that drew their own factory record do)'
        elif str(error) == 'No answer':
            hint = ' (wrong address or token, or the unit is not reachable; a unit does not answer a request it cannot authenticate)'
        print(f'matter-onboarding: {error}{hint}', file=sys.stderr)
        return 1
    finally:
        unit.close()
    if args.json:
        print(json.dumps(result, indent=2))
        return 0
    print(f'QR code text:        {result["qr"]}')
    print(f'Manual pairing code: {grouped(result["manual"])}')
    print(f'Discriminator:       {result.get("discriminator")}')
    print(f'Commissioned:        {"yes" if result.get("commissioned") else "no"}'
          f' ({result.get("fabrics", 0)} fabric(s))')
    print('This is the commissioning secret of the unit. Keep it as you keep the LAN token.')
    return 0


if __name__ == '__main__':
    sys.exit(main())
