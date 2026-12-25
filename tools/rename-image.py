#!/usr/bin/env python3
"""The image for all five purifiers under the name of an image for one model.

usage: rename-image.py <airpurifier_matter-ota.bin> <new project name> <OTA signing key.pem> <output-ota.bin>

An installed application takes an update only under its own project name. An image for one model therefore cannot be
followed by the image for all five, which has another name. The same image under the old name can: only the name in the
application descriptor, the image's checksum and digest, the signature and the digest in the Matter header change. Once
it runs, it takes `airpurifier_matter` as the next update (main/ota_identity.c).
"""
import hashlib
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from release_policy import app_descriptor

UNIFIED = 'airpurifier_matter'
OLD = ('airpurifier_3h_matter', 'airpurifier_meb1_matter', 'airpurifier_mb5_matter', 'airpurifier_vb4_matter',
       'airpurifier_za1_matter')
SIGNATURE = 68  # version word and r, s of the ECDSA scheme without secure boot
MAGIC = 0x1BEEF11E


def segments_end(app):
    """Where the segments end and the XOR of their bytes."""
    at, checksum = 24, 0xEF
    for _ in range(app[1]):
        size = struct.unpack_from('<I', app, at + 4)[0]
        for byte in app[at + 8:at + 8 + size]:
            checksum ^= byte
        at += 8 + size
    return at, checksum


def body(app):
    """The image up to its digest, without padding and signature."""
    at, checksum = segments_end(app)
    last = at | 15  # the checksum is the last byte of a 16-byte line
    if app[last] != checksum or app[23] != 1:
        raise ValueError('not an ESP image with a checksum and a digest')
    return last


def rename(app, name):
    """The unsigned image under another name."""
    if app_descriptor(app)[0] != UNIFIED or name not in OLD:
        raise ValueError(f'{UNIFIED} can only become one of {", ".join(OLD)}')
    last = body(app)
    if app[last + 1:last + 33] != hashlib.sha256(app[:last + 1]).digest():
        raise ValueError('the digest of the image is wrong')
    new = bytearray(app[:-SIGNATURE])
    new[80:112] = name.encode().ljust(32, b'\0')
    new[last] = segments_end(new)[1]
    new[last + 1:last + 33] = hashlib.sha256(new[:last + 1]).digest()
    return bytes(new)


def wrap(container, app, signed):
    """The Matter container with `signed` in place of `app`, which has the same length."""
    header = container[:-len(app)]
    digest = hashlib.sha256(app).digest()
    if struct.unpack_from('<I', header)[0] != MAGIC or header.count(digest) != 1 or len(signed) != len(app):
        raise ValueError('not a Matter container of this image')
    return header.replace(digest, hashlib.sha256(signed).digest()) + signed


def main(arguments):
    if len(arguments) != 4:
        raise SystemExit(__doc__)
    source, name, key, output = arguments
    container = Path(source).read_bytes()
    app = container[16 + struct.unpack_from('<I', container, 12)[0]:]
    with tempfile.TemporaryDirectory() as folder:
        unsigned, signed = Path(folder) / 'unsigned.bin', Path(folder) / 'signed.bin'
        unsigned.write_bytes(rename(app, name))
        subprocess.run(['espsecure.py', 'sign_data', '--version', '1', '--keyfile', key, '--output', str(signed),
                        str(unsigned)], check=True, stdout=subprocess.DEVNULL)
        result = wrap(container, app, signed.read_bytes())
    Path(output).write_bytes(result)
    print(hashlib.sha256(result).hexdigest(), output)


if __name__ == '__main__':
    main(sys.argv[1:])
