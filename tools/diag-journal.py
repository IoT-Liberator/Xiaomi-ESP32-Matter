#!/usr/bin/env python3
"""Read a unit's diagnostic journal over MIIO LAN and print it (docs/DIAG_JOURNAL.md).

The journal survives a software restart, not a power cut: the starts since the power came, the
events of Matter commissioning, the panel's pairing code and the Cloud, and the last warning and
error lines of the log. It holds no code, passcode, token or key.

    tools/diag-journal.py --address 192.168.1.50 --token 00112233445566778899aabbccddeeff

It contacts exactly the address given, with exactly the token given. Standard library only; the
protocol is in tools/miio_lan.py.
"""
import argparse
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from miio_lan import PORT, MiioError, Unit  # noqa: E402

RESETS = {0: 'unknown', 1: 'power-on', 2: 'external', 3: 'software', 4: 'panic', 5: 'interrupt watchdog',
          6: 'task watchdog', 7: 'other watchdog', 8: 'deep sleep', 9: 'brownout', 10: 'SDIO'}
NETWORK = {0: 'unprov', 1: 'uap', 2: 'offline', 3: 'local', 4: 'cloud', 5: 'updating'}
SESSIONS = {1: 'PASE', 2: 'CASE'}


def describe(code, arg):
    if code == 1:
        return f'start ({RESETS.get(arg, arg)} reset)'
    if code == 2:
        return 'restart: update installed' if arg == 1 else 'restart asked (MCU or miIO request)'
    if code == 3:
        return 'commissioning window open (' + ('basic: the factory code' if arg == 1 else
                                                 "enhanced: an admin's code") + ')'
    if code == 4:
        return 'commissioning window closed'
    if code == 5:
        return f'secure session established: {SESSIONS.get(arg >> 8, arg >> 8)}, transport {arg & 0xff}'
    if code == 6:
        return 'a commissioner started a PASE'
    if code == 15:
        return 'commissioning session ended (a PASE that failed if no PASE session came before)'
    if code == 7:
        return 'fail-safe expired'
    if code == 8:
        return f'commissioning complete ({arg} fabrics)'
    if code == 9:
        return f'fabric removed ({arg} left)'
    if code == 10:
        return 'Cloud online'
    if code == 11:
        return 'Cloud session ended (the reason is in the log below)'
    if code == 12:
        return 'pairing code shown on the panel'
    if code == 13:
        return ("panel: an admin's window, timer and Matter mark only" if arg == 2
                else 'panel: pairing indication hidden')
    if code == 14:
        return f'network state to the MCU: {NETWORK.get(arg, arg)}'
    return f'event {code} ({arg})'


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--address', required=True, help='IPv4 address of the unit; nothing else is contacted')
    parser.add_argument('--token', required=True, help="the unit's LAN token, 32 hexadecimal digits")
    parser.add_argument('--port', type=int, default=PORT, help=argparse.SUPPRESS)
    parser.add_argument('--timeout', type=float, default=3.0, help='seconds to wait for each answer')
    parser.add_argument('--json', action='store_true', help='print the raw answers as JSON')
    args = parser.parse_args(argv)
    try:
        token = bytes.fromhex(args.token)
    except ValueError:
        token = b''
    if len(token) != 16:
        parser.error('Give a token of 32 hexadecimal digits')
    unit = Unit(args.address, token, port=args.port, timeout=args.timeout)
    try:
        unit.hello()
        events = unit.call('diag.get', {'part': 'events'})
        log, offset = '', 0
        while True:
            part = unit.call('diag.get', {'part': 'log', 'offset': offset})
            log += part['log']
            if part['next'] >= part['used'] or not part['log']:
                break
            offset = part['next']
    except MiioError as e:
        print(f'error: {e}', file=sys.stderr)
        return 1
    finally:
        unit.close()
    if args.json:
        print(json.dumps({'events': events, 'log': log}, indent=2))
        return 0
    print(f"Starts since the power came: {events['boots']}")
    for boot, ms, code, arg in events['events']:
        print(f'  start {boot:>3} {ms / 1000:>9.1f} s  {describe(code, arg)}')
    print('Last warnings and errors:')
    print(''.join('  ' + line + '\n' for line in log.splitlines()), end='')
    return 0


if __name__ == '__main__':
    sys.exit(main())
