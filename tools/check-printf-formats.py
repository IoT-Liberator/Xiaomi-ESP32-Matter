#!/usr/bin/env python3
"""Reject printf/scanf conversions that the firmware's size-reduced C library formatter mishandles.

The "nano" formatter accepts one length modifier out of h, l and L. It has no ll, hh, j, z, t or
q modifier and no positional arguments, and it does not report them: the conversion prints wrong
text. Use main/decimal64.h for 64-bit integers and cast size_t, ptrdiff_t and 8-bit values to a
type with a supported conversion.
"""
import argparse
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
CONVERSION = re.compile(r'%[-+ #0]*(?:\*|\d+)?(?:\.(?:\*|\d+)?)?(?:hh|ll|[jztq])[diouxXn]|%\d+\$')
# <inttypes.h> names that expand to an unsupported modifier: 64-bit and maximum width (ll or j)
# and 8-bit (hh). The 16-bit, 32-bit and pointer-width names expand to none, h or l.
MACRO = re.compile(r'\b(?:PRI|SCN)[diouxX](?:(?:LEAST|FAST)?(?:8|64)|MAX)\b')


STRING = re.compile(r'"((?:[^"\\]|\\.)*)"')


def findings(text):
    """(line number, offending text) for every unsupported conversion in a source text.

    Conversions are looked for inside string literals only (a modulo expression is not one);
    the <inttypes.h> names are looked for anywhere on the line.
    """
    found = []
    for number, line in enumerate(text.splitlines(), 1):
        literals = ' '.join(STRING.findall(line))
        found += [(number, match.group(0)) for match in CONVERSION.finditer(literals)]
        found += [(number, match.group(0)) for match in MACRO.finditer(line)]
    return found


def firmware_sources(root=ROOT):
    """Sources compiled into the firmware; host-only test code is not."""
    for directory in ('main', 'components', 'products', 'robot/main'):
        for path in sorted((root / directory).rglob('*')):
            if path.suffix in ('.c', '.cpp', '.h') and 'test' not in path.relative_to(root).parts:
                yield path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('paths', nargs='*', type=Path, help='default: all firmware sources')
    args = parser.parse_args()
    paths = args.paths or list(firmware_sources())
    failures = 0
    for path in paths:
        for number, text in findings(path.read_text()):
            print(f'{path}:{number}: unsupported conversion {text}')
            failures += 1
    if failures:
        raise SystemExit(f'{failures} conversion(s) the firmware formatter cannot print; see {Path(__file__).name}')
    print(f'printf formats: {len(paths)} firmware sources use supported conversions only')


if __name__ == '__main__':
    main()
