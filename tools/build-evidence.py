#!/usr/bin/env python3
"""Collect, from a finished firmware build tree, the evidence the size budget relies on.

Writes into the output directory:
  chip-build-flags.txt  how the connectedhomeip GN build was configured and optimised
  stack-usage.txt       compiler-reported frame sizes of the application's own functions
"""
import argparse
from collections import Counter
from pathlib import Path
import re

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('build', type=Path)
parser.add_argument('out', type=Path)
args = parser.parse_args()

chip = args.build / 'esp-idf/chip'
lines = ['# args.gn (compiler flag lists omitted)']
lines += [line for line in (chip / 'args.gn').read_text().splitlines() if not line.startswith('target_cflags')]
toolchain = chip / 'toolchain.ninja'
rules = [line.strip() for line in (toolchain.read_text().splitlines() if toolchain.is_file() else [])
         if line.strip().startswith('command =') and '${cflags' in line]
lines += ['', '# compile rules: the order in which flag groups reach the compiler'] + sorted(set(rules))
orders = Counter()
for ninja in sorted(chip.glob('obj/**/*.ninja')):
    groups = {}
    for line in ninja.read_text().splitlines():
        match = re.match(r'(cflags|cflags_c|cflags_cc) = (.*)', line)
        if match:
            groups[match.group(1)] = re.findall(r'(?<!\S)-O\S+', match.group(2))
    if groups:
        orders[' '.join(f'{name}[{" ".join(found)}]' for name, found in sorted(groups.items()))] += 1
lines += ['', '# optimisation flags per GN target, by flag group (the last flag on a command line wins)']
lines += [f'{count:5d} targets: {order}' for order, count in orders.most_common()]
if not orders:
    raise SystemExit('No connectedhomeip compile flags found')
(args.out / 'chip-build-flags.txt').write_text('\n'.join(lines) + '\n')

frames = []
for path in sorted((args.build / 'esp-idf/main').rglob('*.su')):
    for line in path.read_text().splitlines():
        location, size, kind = line.rsplit('\t', 2)
        frames.append((int(size), kind, location))
if not frames:
    raise SystemExit('No stack usage data found')
(args.out / 'stack-usage.txt').write_text(
    ''.join(f'{size}\t{kind}\t{location}\n' for size, kind, location in sorted(frames, reverse=True)))
