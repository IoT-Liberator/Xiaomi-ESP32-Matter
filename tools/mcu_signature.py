"""The signature of this project's MCU firmware (docs/MCU_UPDATE.md, "Who made the image").

A block of 0x80 bytes in the reserved bytes of the stock slot header, at 0x008, as
main/stm32_update_store.h describes it; ECDSA over P-256 of the SHA-256 of its first 0x40 bytes.
The cryptography is OpenSSL's, through its command line: no private key is read by this module,
it is a path given to `openssl`, and nothing here prints key material.
"""
import hashlib
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import zlib

SLOT_MIN, SLOT_MAX, SLOT_BASE = 0x1001, 0x34000, 0x0800C000
VECTORS = 0x200
OFFSET, BYTES, MESSAGE = 0x008, 0x80, 0x40
MAGIC, FORMAT, KIND_APP, ECDSA_P256 = b'MSIG', 1, 1, 1
# The others: the complete transfer file behind the same header (main/stm32_update_store.h).
# Product: kind, length of the file, load address, end of the RAM. An Elite file has no fixed length, this is the most.
RAW = {'meb1': (2, 229388, 0x08008000, 0x20040000),
       'mb5': (3, 227330, 0x08008000, 0x2000C000), 'vb4': (4, 227330, 0x08008000, 0x2000C000),
       'za1': (5, 236695, 0x08002000, 0x20010000)}
RAW_KINDS = {values[0]: product for product, values in RAW.items()}
KEY_BYTES = 65
# DER SubjectPublicKeyInfo of a P-256 key, up to the uncompressed point (RFC 5480).
P256_SPKI = bytes.fromhex('3059301306072a8648ce3d020106082a8648ce3d030107034200')
P256_ORDER = 0xFFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551


class SignatureError(Exception):
    pass


def crc(data):
    """The slot CRC: reflected 0xEDB88320, initial value zero, no final XOR."""
    return zlib.crc32(data, 0xFFFFFFFF) ^ 0xFFFFFFFF


def openssl(*arguments, data=None):
    result = subprocess.run(('openssl',) + arguments, input=data, capture_output=True)
    if result.returncode:
        # OpenSSL's messages name files and reasons, never key material.
        raise SignatureError(f'openssl {arguments[0]} failed: {result.stderr.decode(errors="replace").strip()}')
    return result.stdout


def public_point(path, private=False):
    """The 65-byte uncompressed point of a P-256 key in a PEM file (public, or private with
    `private`). Any other kind of key is refused."""
    der = openssl('pkey', '-in', str(path), *(() if private else ('-pubin',)), '-pubout', '-outform', 'DER')
    if len(der) != len(P256_SPKI) + KEY_BYTES or not der.startswith(P256_SPKI) or der[len(P256_SPKI)] != 4:
        raise SignatureError(f'{path}: not a P-256 key')
    return der[len(P256_SPKI):]


REPOSITORY = Path(__file__).resolve().parents[1]


def outside_repository(path):
    """A private key never lives in the working tree: refused there, even where .gitignore would
    keep it out of a commit."""
    resolved = Path(path).expanduser().resolve()
    if resolved == REPOSITORY or REPOSITORY in resolved.parents:
        raise SignatureError(f'{path}: inside the repository; keep private keys outside it')
    return resolved


def keygen(directory):
    """A P-256 key pair in `directory` (created with mode 0700): mcu-bench.pem (0600) and
    mcu-bench.pub.pem. An existing key is never overwritten."""
    directory = outside_repository(directory)
    directory.mkdir(mode=0o700, parents=True, exist_ok=True)
    private, public = directory / 'mcu-bench.pem', directory / 'mcu-bench.pub.pem'
    if private.exists() or public.exists():
        raise SignatureError(f'{directory}: holds a bench key already; it is kept')
    descriptor = os.open(private, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    os.close(descriptor)
    try:
        openssl('genpkey', '-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-256', '-out', str(private))
        openssl('pkey', '-in', str(private), '-pubout', '-out', str(public))
    except SignatureError:
        private.unlink(missing_ok=True)
        public.unlink(missing_ok=True)
        raise
    return private, public


def key_id(point):
    return hashlib.sha256(point).digest()[:8]


def check_raw_file(product, data):
    """A transfer file: vectors, its sum and XOR (Elite: length and CRC of the application), the CRC over everything
    before it, and the board's name that this project's images carry. 4 and 4 Pro files differ in nothing else."""
    _, size, base, ram = RAW[product]
    elite = product == 'meb1'
    if len(data) != size if not elite else not SLOT_MIN < len(data) <= size:
        raise SignatureError(f'{len(data)} bytes: a file for {product} has {"up to " if elite else ""}{size}')
    body = data[8:-4] if elite else data[:-6]
    stack, reset = struct.unpack_from('<II', body)
    if stack & 3 or not 0x20000000 < stack <= ram:
        raise SignatureError('the initial stack pointer is not in RAM')
    if not reset & 1 or not base + 8 <= reset < base + len(body):
        raise SignatureError('the reset vector is not inside the application')
    if elite:
        checks = struct.unpack_from('<II', data) == (crc(body), len(body))
    else:
        xor = 0
        for byte in body:
            xor ^= byte
        checks = data[-6:-4] == bytes((sum(body) & 0xFF, xor))
    if not checks or struct.unpack('<I', data[-4:])[0] != crc(data[:-4]):
        raise SignatureError('the checks inside the file are wrong')
    named = {match.decode() for match in re.findall(rb'(meb1|mb5|vb4|za1) stock-loader', body)}
    if named != {product}:
        raise SignatureError(f'the file is not for {product}: it names {", ".join(sorted(named)) or "no board"}')


def wrap_raw(product, data):
    """The container of a transfer file with its kind and nothing signed: what sign() takes."""
    check_raw_file(product, data)
    image = bytearray(b'\xff' * VECTORS + data)
    struct.pack_into('<I', image, 4, len(image))
    struct.pack_into('<I', image, 0, crc(bytes(image[8:])))
    return bytes(image)


def check_slot(image, kind=KIND_APP):
    """Check the 3H slot length, CRC and startup vectors described in docs/MCU_UPDATE.md, or the container of
    another product's file."""
    if kind == KIND_APP and not SLOT_MIN <= len(image) <= SLOT_MAX:
        raise SignatureError(f'{len(image)} bytes: a slot image has {SLOT_MIN} to {SLOT_MAX}')
    stored_crc, length = struct.unpack_from('<II', image)
    if kind != KIND_APP:
        if length != len(image) or stored_crc == 0 or stored_crc != crc(image[8:]):
            raise SignatureError('the container header is wrong')
        return check_raw_file(RAW_KINDS[kind], image[VECTORS:])
    stack, reset = struct.unpack_from('<II', image, VECTORS)
    if length != len(image):
        raise SignatureError(f'the slot header names {length} bytes and the image has {len(image)}')
    if stored_crc == 0 or stored_crc != crc(image[8:]):
        raise SignatureError('the slot CRC is wrong or zero')
    if stack & 3 or not 0x20000000 < stack <= 0x20040000:
        raise SignatureError('the initial stack pointer is not in RAM')
    if not reset & 1 or not SLOT_BASE + VECTORS + 8 <= reset < SLOT_BASE + length:
        raise SignatureError('the reset vector is not inside the image')


def parse_version(text):
    """`MAJOR.MINOR.PATCH` or `MAJOR.MINOR.PATCH+BUILD`."""
    core, _, build = text.partition('+')
    try:
        parts = [int(part) for part in core.split('.')]
        build = int(build) if build else 0
    except ValueError:
        parts = []
    if len(parts) != 3 or not all(0 <= part <= 0xFFFF for part in parts) or not 0 <= build <= 0xFFFFFFFF:
        raise SignatureError(f'version "{text}": give MAJOR.MINOR.PATCH or MAJOR.MINOR.PATCH+BUILD')
    return (*parts, build)


def _message(version, length, point, payload, kind=KIND_APP):
    major, minor, patch, build = version
    return (MAGIC + struct.pack('<HBB', FORMAT, kind, ECDSA_P256)
            + struct.pack('<HHHHII', major, minor, patch, 0, build, length)
            + key_id(point) + hashlib.sha256(payload).digest())


def _der_to_rs(der):
    """r and s of a DER ECDSA-Sig-Value, 32 bytes each."""
    def integer(position):
        if der[position] != 0x02:
            raise SignatureError('not a DER signature')
        size = der[position + 1]
        value = int.from_bytes(der[position + 2:position + 2 + size], 'big')
        return value, position + 2 + size
    if len(der) < 8 or der[0] != 0x30 or der[1] != len(der) - 2:
        raise SignatureError('not a DER signature')
    r, position = integer(2)
    s, position = integer(position)
    if position != len(der) or not 0 < r < P256_ORDER or not 0 < s < P256_ORDER:
        raise SignatureError('not a P-256 signature')
    return r.to_bytes(32, 'big') + s.to_bytes(32, 'big')


def _rs_to_der(rs):
    def integer(value):
        body = value.lstrip(b'\0') or b'\0'
        if body[0] & 0x80:
            body = b'\0' + body
        return b'\x02' + bytes([len(body)]) + body
    body = integer(rs[:32]) + integer(rs[32:])
    return b'\x30' + bytes([len(body)]) + body


def sign(image, key_path, version, product=None):
    """The image with its signature block and its slot CRC again. `image` is a slot image as the
    packer writes it, or wrap_raw() with its `product`: every reserved byte of the header still 0xFF."""
    image = bytearray(image)
    kind = RAW[product][0] if product else KIND_APP
    check_slot(image, kind)
    if image[OFFSET:VECTORS] != b'\xff' * (VECTORS - OFFSET):
        raise SignatureError('the reserved bytes of the slot header are not erased: signed already, or not a packed image')
    point = public_point(key_path, private=True)
    message = _message(version, len(image), point, bytes(image[VECTORS:]), kind)
    rs = _der_to_rs(openssl('dgst', '-sha256', '-sign', str(key_path), data=message))
    image[OFFSET:OFFSET + BYTES] = message + rs
    struct.pack_into('<I', image, 0, crc(bytes(image[8:])))
    verify(bytes(image), point)
    return bytes(image)


def fields(image):
    """What the block says, without checking the signature: (major, minor, patch, build), length,
    key id, payload digest, r and s. SignatureError when the image has no block."""
    if len(image) < VECTORS:
        raise SignatureError('too short for a slot header')
    block = image[OFFSET:OFFSET + BYTES]
    magic, form, kind, algorithm = block[:4], *struct.unpack_from('<HBB', block, 4)
    major, minor, patch, zero, build, length = struct.unpack_from('<HHHHII', block, 8)
    if magic != MAGIC or form != FORMAT or kind not in (KIND_APP, *RAW_KINDS) or algorithm != ECDSA_P256 or zero:
        raise SignatureError("no signature block: not a signed image of this project's MCU firmware")
    return (major, minor, patch, build), length, block[0x18:0x20], block[0x20:0x40], block[MESSAGE:BYTES]


def verify(image, point):
    """Raises SignatureError unless the firmware would take the signature: the rules of
    main/stm32_update_store.c, with OpenSSL for the curve."""
    version, length, named_key, digest, rs = fields(image)
    check_slot(image, image[OFFSET + 6])
    if length != len(image):
        raise SignatureError(f'the signature is for {length} bytes and the image has {len(image)}')
    if image[OFFSET + BYTES:VECTORS] != b'\xff' * (VECTORS - OFFSET - BYTES):
        raise SignatureError('bytes after the signature block are not erased')
    if digest != hashlib.sha256(image[VECTORS:]).digest():
        raise SignatureError('the image is not the one the signature names')
    if named_key != key_id(point):
        raise SignatureError('signed with another key')
    if not any(rs[:32]) or not any(rs[32:]):
        raise SignatureError('the signature is empty')
    with tempfile.TemporaryDirectory(prefix='mcu-signature-') as directory:
        key = os.path.join(directory, 'key.pem')
        signature = os.path.join(directory, 'signature.der')
        with open(key, 'wb') as out:
            out.write(openssl('pkey', '-pubin', '-inform', 'DER', '-outform', 'PEM', data=P256_SPKI + point))
        with open(signature, 'wb') as out:
            out.write(_rs_to_der(rs))
        result = subprocess.run(('openssl', 'dgst', '-sha256', '-verify', key, '-signature', signature),
                                input=image[OFFSET:OFFSET + MESSAGE], capture_output=True)
    if result.returncode:
        raise SignatureError('the signature does not verify')
    return version


def c_source(point):
    """The public key as the firmware links it (main/stm32_update_store.h)."""
    rows = [', '.join(f'0x{byte:02x}' for byte in point[i:i + 12]) for i in range(0, len(point), 12)]
    return ('/* Generated by tools/sign-mcu-image.py from the public key of the MCU firmware\'s signing\n'
            f' * key, key id {key_id(point).hex()}. Not a secret. */\n'
            '#include "stm32_update_store.h"\n\n'
            'const uint8_t stm32_update_signing_key[STM32_UPDATE_KEY_BYTES] = {\n'
            + ''.join(f'    {row},\n' for row in rows) + '};\n')
