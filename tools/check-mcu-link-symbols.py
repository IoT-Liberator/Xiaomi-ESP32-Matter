#!/usr/bin/env python3
"""Check a linked ESP32 image against the product catalog.

Pass the model id and a linker map, or an nm listing of the final ELF.
Every image must contain a miot_ symbol. A stock-MCU model fails if any
symbol name starts with miot_ext_, stm32_update_ or mlink_. A rust-MCU model
must contain a miot_ext_ symbol (the MIIO extensions, docs/MIIO_EXTENSIONS.md)
and no mlink_ symbol: mlink is gone. stm32_update_ may appear on a rust image
and is not required.
"""
import argparse
import re
import sys
from pathlib import Path

from product_catalog import get

EXT_PREFIX = 'miot_ext_'
MLINK_PREFIX = 'mlink_'
UPDATE_PREFIX = 'stm32_update_'
MIOT_PREFIX = 'miot_'

# BSD nm, with or without the size column from `nm -S`:
#   400d1234 T miot_ext_tick
#   400d1234 00000040 T miot_ext_tick
#            U miot_ext_complete
_NM_DEFINED = re.compile(
    r'^[0-9a-fA-F]{8,}(?:[ \t]+[0-9a-fA-F]+)?[ \t]+([A-Za-z?])[ \t]+(\S+)[ \t]*$')
_NM_UNDEFINED = re.compile(r'^[ \t]+([A-Za-z?])[ \t]+(\S+)[ \t]*$')
# GNU ld map, symbol value line:
#                   0x400d1234                miot_ext_tick
_MAP_DEF = re.compile(
    r'^[ \t]+0x[0-9a-fA-F]+[ \t]+(\S+)[ \t]*(?:=.*)?$')
# Cross-reference row: symbol, a wide column gap, then a path or an address.
_CREF = re.compile(r'^([A-Za-z_][A-Za-z0-9_.$]*)[ \t]{2,}(\S.*?)\s*$')
# Archive member pulled in to satisfy a reference: "... (miot_ext_tick)"
_PULL = re.compile(r'\(([A-Za-z_][A-Za-z0-9_]*)\)\s*$')
_FILE_SUFFIXES = ('.o', '.obj', '.a', '.c', '.h', '.cc', '.cpp', '.s', '.S')


class LinkSymbolError(Exception):
    pass


def _symbol_name(token):
    if not re.fullmatch(r'[A-Za-z_][A-Za-z0-9_.$]*', token):
        return None
    if token.endswith(_FILE_SUFFIXES):
        return None
    return token


def _cref_target(rest):
    head = rest.split()[0]
    if head.startswith('0x') or re.fullmatch(r'[0-9a-fA-F]{8,}', head):
        return True
    return '/' in head or '.a(' in rest or head.endswith(('.o', '.obj', '.a', '.elf'))


def extract_symbols(text):
    """Symbol names from a GNU ld map or a BSD nm listing. Other text is ignored."""
    found = set()
    for line in text.splitlines():
        defined = _NM_DEFINED.match(line)
        if defined:
            name = _symbol_name(defined.group(2))
            if name:
                found.add(name)
            continue
        undefined = _NM_UNDEFINED.match(line)
        if undefined:
            name = _symbol_name(undefined.group(2))
            if name:
                found.add(name)
            continue
        mapped = _MAP_DEF.match(line)
        if mapped:
            name = _symbol_name(mapped.group(1))
            if name:
                found.add(name)
            continue
        cref = _CREF.match(line)
        if cref and _cref_target(cref.group(2)):
            name = _symbol_name(cref.group(1))
            if name:
                found.add(name)
            continue
        if '.a' in line or '.obj' in line or line.rstrip().endswith('.o)'):
            pulled = _PULL.search(line)
            if pulled:
                found.add(pulled.group(1))
    return found


def _prefixed(symbols, prefix):
    return sorted(name for name in symbols if name.startswith(prefix))


def check_text(model_id, text):
    model = get(model_id)
    symbols = extract_symbols(text)
    miot = _prefixed(symbols, MIOT_PREFIX)
    ext = _prefixed(symbols, EXT_PREFIX)
    mlink = _prefixed(symbols, MLINK_PREFIX)
    update = _prefixed(symbols, UPDATE_PREFIX)
    if not miot:
        raise LinkSymbolError(
            f'{model.mcu_firmware} MCU model {model.id} contains no miot_ symbol')
    if mlink:
        raise LinkSymbolError(
            f'MCU model {model.id} contains mlink symbols: {", ".join(mlink)}')
    if model.mcu_firmware == 'stock' and (ext or update):
        names = ', '.join(ext + update)
        raise LinkSymbolError(
            f'stock MCU model {model.id} contains MIIO-extension or MCU-update symbols: {names}')
    if model.mcu_firmware == 'rust' and not ext:
        raise LinkSymbolError(f'rust MCU model {model.id} contains no miot_ext_ symbol')

def check_file(model_id, path):
    data = Path(path).read_bytes()
    if data.startswith(b'\x7fELF'):
        raise LinkSymbolError(f'{path} is an ELF; pass a linker map or an nm listing of it')
    check_text(model_id, data.decode('utf-8', errors='replace'))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('model', help='product model id')
    parser.add_argument('listing', type=Path, help='linker map or nm listing of the final ELF')
    args = parser.parse_args(argv)
    try:
        check_file(args.model, args.listing)
    except KeyError as error:
        parser.error(str(error))
    except OSError as error:
        parser.error(str(error))
    except LinkSymbolError as error:
        print(f'error: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
