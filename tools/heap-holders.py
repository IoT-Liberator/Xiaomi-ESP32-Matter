#!/usr/bin/env python3
"""Who held the heap at its worst, from the UART log of a CONFIG_HEAP_USE_HOOKS bench build.

Usage: heap-holders.py LOG ELF [ADDR2LINE]. At each new low of the largest free block, a
diagnostic build prints a "service_heap: new low" line followed by "heap_holders:" and one
"HH bytes pc pc [pc]" line per caller (main/heap_trace_hooks.c). This takes the block printed at the
lowest largest block after the last boot banner ("rst:"), symbolises the callers against ELF and
prints the bytes each held then, largest first.
"""
import re
import subprocess
import sys

LOW = re.compile(r'service_heap: new low, largest block (\d+), free (\d+)')


def main():
    log, elf = sys.argv[1], sys.argv[2]
    a2l = sys.argv[3] if len(sys.argv) > 3 else 'xtensa-esp32-elf-addr2line'
    lines = open(log, 'rb').read().replace(b'\0', b'').decode('utf-8', 'replace').splitlines()
    start = max((i for i, line in enumerate(lines) if 'rst:' in line), default=0)
    best = None
    current = None
    for line in lines[start:]:
        low = LOW.search(line)
        if low:
            current = {'largest': int(low.group(1)), 'free': int(low.group(2)), 'held': []}
            if best is None or current['largest'] <= best['largest']:
                best = current
            continue
        parts = line.split()
        if current is not None and len(parts) in (4, 5) and parts[0] == 'HH' and parts[1].isdigit():
            current['held'].append((int(parts[1]),) + tuple(parts[2:]))
    if not best:
        raise SystemExit('no "service_heap: new low" line after the last start')
    pcs = sorted({pc for held in best['held'] for pc in held[1:]})
    out = subprocess.run([a2l, '-f', '-C', '-e', elf] + ['0x' + pc for pc in pcs],
                         capture_output=True, text=True, check=True).stdout.split('\n') if pcs else []
    name = {pc: out[2 * i] for i, pc in enumerate(pcs)}
    held = sorted(best['held'], reverse=True)
    print(f"lowest largest block {best['largest']}, free {best['free']}; "
          f"held in allocations of 256 bytes or more: {sum(h[0] for h in held)} bytes")
    for size, *stack in held:
        print(f'{size:7d}  ' + ' < '.join(name[pc][:40] for pc in stack))


if __name__ == '__main__':
    main()
