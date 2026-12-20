#!/usr/bin/env python3
"""Wrap a signed ESP32 application for the stock Xiaomi updater.

The input is the application itself, also used as the Matter OTA payload.
The Xiaomi download appends a little-endian reflected CRC-32 with zero
initial state and no final XOR. This package never contains a partition
table, a bootloader or the Matter TLV header.
"""

import argparse
import hashlib
from pathlib import Path
import struct
import zlib

from release_policy import app_descriptor


def package(application):
    app_descriptor(application)
    crc = zlib.crc32(application, 0xFFFFFFFF) ^ 0xFFFFFFFF
    return application + struct.pack("<I", crc)


def write_xiaomi(application):
    data = package(application.read_bytes())
    output = application.with_name(f"{application.stem}-xiaomi.bin")
    output.write_bytes(data)
    return {
        "xiaomi_file": output.name,
        "xiaomi_bytes": len(data),
        "xiaomi_sha256": hashlib.sha256(data).hexdigest(),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("application", type=Path, help="Signed ESP32 .bin")
    args = parser.parse_args()
    try:
        report = write_xiaomi(args.application)
    except (OSError, ValueError) as error:
        parser.error(str(error))
    print(report["xiaomi_sha256"], report["xiaomi_file"])


if __name__ == "__main__":
    main()
