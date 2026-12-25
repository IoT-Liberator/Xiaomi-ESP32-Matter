#!/usr/bin/env python3
"""Check which public keys an ESP32 image holds: for its own updates and for MCU images.

usage: check-image-keys.py <image.bin> <OTA signing key.pem> [<public key of MCU images.pem>]

The image is what decides: a build folder used before with another key can keep that key in the image although the
key files beside it are the right ones. An image with a wrong key refuses every later update with the right one.
"""
import sys

from mcu_signature import public_point


def problems(image, ota_point, mcu_point=None):
    """The points are 65 bytes. ESP-IDF embeds the OTA key without the leading 0x04."""
    found = []
    if ota_point[1:] not in image:
        found.append('the image does not hold the public half of the OTA signing key')
    if mcu_point is not None and mcu_point not in image:
        found.append('the image does not hold the public key of MCU images')
    return found


def main(arguments):
    if len(arguments) not in (2, 3):
        raise SystemExit(__doc__)
    with open(arguments[0], 'rb') as file:
        image = file.read()
    found = problems(image, public_point(arguments[1], private=True),
                     public_point(arguments[2]) if len(arguments) == 3 else None)
    if found:
        raise SystemExit(f'{arguments[0]}: ' + '; '.join(found))
    print('The image holds the public keys it was built with')


if __name__ == '__main__':
    main(sys.argv[1:])
