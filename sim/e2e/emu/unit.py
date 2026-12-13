#!/usr/bin/env python3
"""Run the real ESP32 image in esp-emu with the synthetic fixture and probe MIIO LAN.

  unit.py make-flash --build DIR --out flash.bin --efuse unit.efuse
  unit.py make-flash --bootloader BOOT --partitions TABLE --otadata OTA --app APP --model MODEL --out flash.bin --efuse unit.efuse
  unit.py run --esp-emu PATH --flash flash.bin --efuse unit.efuse --elf APP.elf [--seconds 90] [--port 15521]

DIR is an ESP-IDF build directory (bootloader/bootloader.bin, partition_table/partition-table.bin,
ota_data_initial.bin, airpurifier_3h_matter.bin). Explicit paths override those defaults.
The emulated network is closed: restrict=yes, and dns=127.0.0.1 so no lookup leaves the host."""
import argparse
from contextlib import closing
from pathlib import Path
import sys
import time

if __package__:
    from . import identity
    from .runtime import EspEmu
else:
    import identity
    from runtime import EspEmu

HERE = Path(__file__).resolve().parent
FLASH = 0x400000
MINVS = 0x3f8000
SSID = 'e2e-ap'
PASSWORD = 'e2e-pass-0001'
BUILD_FILES = {
    'bootloader': 'bootloader/bootloader.bin',
    'partitions': 'partition_table/partition-table.bin',
    'otadata': 'ota_data_initial.bin',
    'app': 'airpurifier_3h_matter.bin',
}


def make_flash(*, bootloader, partitions, otadata, app, flash, efuse, model=identity.MODEL,
               ssid=SSID, password=PASSWORD, efuse_bytes=None, minvs_bytes=None):
    """Write a 4 MiB Xiaomi flash and an esp-emu eFuse file. Paths accept str or Path.

    Both partitions-stock.csv and sim/e2e/emu/partitions-e2e-test.csv use the same offsets for
    these inputs. Only the first app slot is populated. Supply synthetic efuse_bytes
    or minvs_bytes to replace the corresponding generated fixture. A complete minvs
    fixture carries its own model and network settings.
    """
    image = memoryview(bytearray(b'\xff') * FLASH)
    for offset, path in ((0x1000, bootloader), (0x8000, partitions), (0xd000, otadata), (0x10000, app)):
        data = Path(path).read_bytes()
        image[offset:offset + len(data)] = data
    if minvs_bytes is None:
        minvs_bytes = identity.minvs_image(ssid, password, model=model)
    image[MINVS:MINVS + len(minvs_bytes)] = minvs_bytes
    Path(flash).write_bytes(image)
    Path(efuse).write_bytes(identity.efuse_image() if efuse_bytes is None else efuse_bytes)


def run(a):
    sys.path.insert(0, str(HERE.parents[2] / 'tools'))
    import miio_lan
    with EspEmu(a.esp_emu, a.flash, a.efuse, a.elf, log=a.log, miio_port=a.port,
                ssid=a.ssid, password=a.password, lockstep=False):
        t0, ok = time.monotonic(), False
        while time.monotonic() - t0 < a.seconds and not ok:
            time.sleep(3)
            try:
                with closing(miio_lan.Unit('127.0.0.1', bytes.fromhex(identity.SYNTHETIC_TOKEN),
                                           port=a.port, timeout=3)) as unit:
                    unit.hello()
                    ok = True
            except miio_lan.MiioError:
                pass
    print('MIIO LAN hello: %s after %.0f s' % ('answered' if ok else 'NO ANSWER', time.monotonic() - t0))
    return 0 if ok else 1


def main(argv=None):
    parser = argparse.ArgumentParser()
    sub = parser.add_subparsers(dest='cmd', required=True)
    make = sub.add_parser('make-flash')
    make.add_argument('--build', type=Path, help='ESP-IDF build directory providing default inputs')
    for name, filename in BUILD_FILES.items():
        make.add_argument('--' + name, type=Path, help=f'default: BUILD/{filename}')
    make.add_argument('--model', default=identity.MODEL)
    make.add_argument('--out', required=True)
    make.add_argument('--efuse', required=True)
    probe = sub.add_parser('run')
    probe.add_argument('--esp-emu', required=True)
    probe.add_argument('--flash', required=True)
    probe.add_argument('--efuse', required=True)
    probe.add_argument('--elf', required=True)
    probe.add_argument('--seconds', type=float, default=90)
    probe.add_argument('--port', type=int, default=15521)
    probe.add_argument('--log', default='esp-emu.log')
    for command in (make, probe):
        command.add_argument('--ssid', default=SSID)
        command.add_argument('--password', default=PASSWORD)
    args = parser.parse_args(argv)
    if args.cmd == 'run':
        return run(args)

    inputs = {}
    for name, filename in BUILD_FILES.items():
        path = getattr(args, name)
        if path is None and args.build is None:
            make.error(f'--{name} is required without --build')
        inputs[name] = path if path is not None else args.build / filename
    make_flash(**inputs, flash=args.out, efuse=args.efuse, model=args.model,
               ssid=args.ssid, password=args.password)
    return 0


if __name__ == '__main__':
    sys.exit(main())
