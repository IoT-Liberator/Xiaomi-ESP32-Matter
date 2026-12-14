"""Release identity and final-image checks, independent of the build environment."""
import hashlib
import re
import struct
from pathlib import Path

PROJECT = 'airpurifier_3h_matter'
SEMVER = re.compile(r'(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\Z')


def version_number(version):
    match = SEMVER.fullmatch(version)
    if not match or any(int(part) > 999 for part in match.groups()):
        raise ValueError('Version must be canonical MAJOR.MINOR.PATCH, each component 0..999')
    major, minor, patch = map(int, match.groups())
    number = major * 1_000_000 + minor * 1_000 + patch
    if number == 0:
        raise ValueError('Version 0.0.0 is reserved')
    return number


def source_version(cmake):
    versions = re.findall(r'^set\(PROJECT_VER "([^"]+)"', cmake, re.MULTILINE)
    numbers = re.findall(r'^set\(PROJECT_VER_NUMBER ([0-9]+) ', cmake, re.MULTILINE)
    if len(versions) != 1 or len(numbers) != 1:
        raise ValueError('Expected exactly one source version and numeric version default')
    version, number = versions[0], int(numbers[0])
    if number != version_number(version):
        raise ValueError('PROJECT_VER_NUMBER must equal MAJOR * 1000000 + MINOR * 1000 + PATCH')
    return version, number


def check_published_tags(version, tags):
    """Every prior non-draft stable release must precede this release, including legacy tags."""
    current = version_number(version)
    for tag in tags:
        if tag.startswith('v') and SEMVER.fullmatch(tag[1:]):
            if version_number(tag[1:]) >= current:
                raise ValueError(f'Release must be newer than published stable tag {tag}')


def app_descriptor(app):
    """Project name and version of a signed ESP-IDF application, from its descriptor.

    Layouts are from ESP-IDF esp_app_desc.h and esp_image_format.h: the descriptor opens the
    first segment, behind the 24-byte image header and the 8-byte segment header.
    """
    if len(app) < 288 or app[0] != 0xE9 or app[1] == 0:
        raise ValueError('Invalid ESP application image header')
    segment_size = struct.unpack_from('<I', app, 28)[0]
    if segment_size < 256 or 32 + segment_size > len(app):
        raise ValueError('Invalid first ESP image segment')
    if struct.unpack_from('<I', app, 32)[0] != 0xABCD5432:
        raise ValueError('Missing ESP application descriptor')

    def descriptor_string(offset):
        raw = app[offset:offset + 32]
        if b'\0' not in raw:
            raise ValueError('Unterminated app descriptor string')
        return raw.split(b'\0', 1)[0].decode('utf-8')
    return descriptor_string(80), descriptor_string(48)


def check_artifacts(app, ota, header, version, number, *, expected_project=PROJECT):
    """Check decoded Matter TLV tags plus the signed ESP-IDF app descriptor.

    Header tags and image layouts are from the pinned CHIP ota_image_tool.py and
    ESP-IDF esp_app_desc.h/esp_image_format.h. TLV decoding uses CHIP itself.
    """
    if number != version_number(version):
        raise ValueError('Unexpected release version number')
    if len(ota) < 16:
        raise ValueError('Truncated OTA fixed header')
    magic, total, header_size = struct.unpack_from('<IQI', ota)
    if magic != 0x1BEEF11E or total != len(ota) or not 0 < header_size <= 1024:
        raise ValueError('Invalid OTA magic, total size or header size')
    if 16 + header_size >= len(ota) or ota[16 + header_size:] != app:
        raise ValueError('OTA payload differs from signed application')
    expected = {0: 0xFFF2, 1: 0x8001, 2: number, 3: version, 4: len(app),
                8: 1, 9: hashlib.sha256(app).digest()}
    for tag, value in expected.items():
        actual = header.get(tag)
        # CHIP uint subclasses int; reject bool and strings in numeric fields.
        correct_type = (isinstance(actual, int) and not isinstance(actual, bool)
                        if isinstance(value, int) else type(actual) is type(value))
        if not correct_type or actual != value:
            raise ValueError(f'OTA header tag {tag} does not match expected release')
    project, described = app_descriptor(app)
    if described != version:
        raise ValueError('ESP application descriptor version differs from release')
    if project != expected_project:
        raise ValueError('Wrong ESP application project')
    return {'version': version, 'version_number': number,
            'vendor_id': '0xFFF2', 'product_id': '0x8001',
            'ota_header': 'version, identity, size and SHA256 verified',
            'app_descriptor': 'project and version verified'}


def repository_version():
    return source_version((Path(__file__).resolve().parents[1] / 'CMakeLists.txt').read_text())
