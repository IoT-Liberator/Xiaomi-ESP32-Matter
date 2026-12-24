#!/usr/bin/env python3
"""Sign this project's MCU firmware, check a signature, or give the public key to the build.

    sign-mcu-image.py sign --key PRIVATE.pem --version 0.4.0+17 app-3h.slot.bin app-3h.signed.slot.bin
    sign-mcu-image.py sign --product vb4 --key PRIVATE.pem --version 0.4.0+17 vb4.bin vb4.signed.bin
    sign-mcu-image.py verify --public-key PUBLIC.pem app-3h.signed.slot.bin
    sign-mcu-image.py c-source PUBLIC.pem stm32_update_key.c
    sign-mcu-image.py point PUBLIC.pem
    sign-mcu-image.py keygen ~/.config/airpurifier/mcu-bench

`keygen` draws a P-256 key for a bench into a directory outside this repository: the private
half with mode 0600 and its public half beside it; it prints their paths and the key id only.

The key is P-256; make one with `openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256`
and its public half with `openssl pkey -in PRIVATE.pem -pubout`. The private key is a file given
to OpenSSL and stays out of the repository and of every log (docs/MCU_UPDATE.md, "Who made the
image"). The format of the block is in main/stm32_update_store.h.
"""
import argparse
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import mcu_signature  # noqa: E402


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest='command', required=True)
    one = commands.add_parser('sign', help='sign a packed slot image')
    one.add_argument('--key', type=Path, required=True, help='private P-256 key, PEM')
    one.add_argument('--version', required=True, help='MAJOR.MINOR.PATCH or MAJOR.MINOR.PATCH+BUILD')
    one.add_argument('--product', choices=('3h', *mcu_signature.RAW), default='3h',
                     help='meb1, mb5, vb4 and za1: IMAGE is a transfer file of the Elite, 4, 4 Pro or Smartmi')
    one.add_argument('image', type=Path)
    one.add_argument('out', type=Path)
    one = commands.add_parser('verify', help='check a signed slot image as the firmware does')
    one.add_argument('--public-key', type=Path, required=True, help='public P-256 key, PEM')
    one.add_argument('image', type=Path)
    one = commands.add_parser('c-source', help='the public key as the C source the firmware links')
    one.add_argument('public_key', type=Path)
    one.add_argument('out', type=Path)
    one = commands.add_parser('point', help='print the public key as 130 hexadecimal digits')
    one.add_argument('public_key', type=Path)
    one = commands.add_parser('keygen', help='draw a bench key into a directory outside this repository')
    one.add_argument('directory', type=Path)
    args = parser.parse_args(argv)
    try:
        if args.command in ('sign', 'keygen'):
            mcu_signature.outside_repository(args.key if args.command == 'sign' else args.directory)
        if args.command == 'keygen':
            private, public = mcu_signature.keygen(args.directory)
            print(f'private key: {private} (keep it there, never in the repository or a log)\n'
                  f'public key:  {public} (build with MCU_SIGNING_PUBKEY={public})\n'
                  f'key id {mcu_signature.key_id(mcu_signature.public_point(public)).hex()}')
        elif args.command == 'sign':
            image = args.image.read_bytes()
            product = None if args.product == '3h' else args.product
            if product:
                image = mcu_signature.wrap_raw(product, image)
            signed = mcu_signature.sign(image, args.key, mcu_signature.parse_version(args.version), product)
            args.out.write_bytes(signed)
            print(f'{args.out}: {len(signed)} bytes, version {args.version}, '
                  f'key id {mcu_signature.key_id(mcu_signature.public_point(args.key, private=True)).hex()}')
        elif args.command == 'verify':
            point = mcu_signature.public_point(args.public_key)
            major, minor, patch, build = mcu_signature.verify(args.image.read_bytes(), point)
            print(f'{args.image}: signature valid, version {major}.{minor}.{patch}+{build}, '
                  f'key id {mcu_signature.key_id(point).hex()}')
        elif args.command == 'c-source':
            text = mcu_signature.c_source(mcu_signature.public_point(args.public_key))
            # Rewritten only when it changes, so that a build does not compile it again for nothing.
            if not args.out.exists() or args.out.read_text() != text:
                args.out.write_text(text)
        else:
            print(mcu_signature.public_point(args.public_key).hex())
    except (OSError, mcu_signature.SignatureError) as error:
        print(f'{args.command}: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
