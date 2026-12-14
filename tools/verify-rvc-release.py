#!/usr/bin/env python3
"""Verify the MJSTG1 FULL release against the signed app and its Matter envelope."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from types import SimpleNamespace

from release_policy import check_artifacts, repository_version
from storage_layout import LAYOUT, STOCK_TABLE, app_slot_bytes, parse_binary, parse_csv

REPO = Path(__file__).resolve().parents[1]
PROJECT = 'robot_rvc_matter'


def check_profile(cache, config, sources):
    """FULL uses the physical Amicro link, the owner provider and no lab adapters."""
    options = dict(re.findall(r'^(RVC_\w+):\w+=(.*)$', cache, re.MULTILINE))
    expected = {
        'RVC_XIAOMI_CLOUD': 'ON', 'RVC_MIOT_CONTROL': 'ON', 'RVC_SOFTAP_OWNER': 'ON',
        'RVC_UART_DIAGNOSTICS': 'ON', 'RVC_BENCH_AMICRO': 'OFF', 'RVC_BENCH_J1': 'OFF',
        'RVC_SOFTAP_LAB': 'OFF', 'RVC_SOFTAP_ADAPTER': '', 'RVC_SOFTAP_UDP_PROVIDER': '',
    }
    for option, value in expected.items():
        if options.get(option) != value:
            raise ValueError(f'Unexpected FULL option: {option}')
    if options.get('RVC_TEMP_LOG', 'OFF') != 'OFF':
        raise ValueError('The 16.e1 diagnostic is not part of FULL')
    required = {'rvc_softap_owner.cpp', 'robot_link.c', 'rvc_watchdog.c', 'xiaomi_cloud.cpp',
                'rvc_ota.cpp', 'matter_rvc.cpp', 'boot_health.c'}
    excluded = {'session_provider.cpp', 'bench_peer.c', 'rvc_softap_lab.cpp'}
    if required - sources or excluded & sources:
        raise ValueError('Unexpected MJSTG1 FULL source selection')
    settings = dict(re.findall(r'^CONFIG_(\w+)=(.*)$', config, re.MULTILINE))
    for name in ('ENABLE_OTA_REQUESTOR', 'SECURE_SIGNED_ON_UPDATE', 'SECURE_SIGNED_APPS_ECDSA_SCHEME',
                 'BOOTLOADER_APP_ROLLBACK_ENABLE', 'CHIP_OTA_IMAGE_BUILD', 'ESP_WIFI_SOFTAP_SUPPORT',
                 'LWIP_DHCPS', 'FACTORY_COMMISSIONABLE_DATA_PROVIDER', 'FACTORY_DEVICE_INSTANCE_INFO_PROVIDER'):
        if settings.get(name) != 'y':
            raise ValueError(f'Missing FULL setting: {name}')
    for name in ('BOOTLOADER_APP_ANTI_ROLLBACK', 'SECURE_BOOT', 'SECURE_SIGNED_ON_BOOT_NO_SECURE_BOOT',
                 'ENABLE_TEST_SETUP_PARAMS', 'EXAMPLE_COMMISSIONABLE_DATA_PROVIDER', 'EXAMPLE_DAC_PROVIDER'):
        if settings.get(name) == 'y':
            raise ValueError(f'Unexpected FULL setting: {name}')
    if int(settings['DEVICE_VENDOR_ID'], 0) != 0xFFF2 or int(settings['DEVICE_PRODUCT_ID'], 0) != 0x8001:
        raise ValueError('Wrong Matter vendor or product ID')


def verify(build, tag, key):
    version, number = repository_version()
    if tag != 'v' + version:
        raise ValueError('Verification tag differs from source version')
    sources = {Path(item['file']).name for item in json.loads((build / 'compile_commands.json').read_text())}
    check_profile((build / 'CMakeCache.txt').read_text(), (build.parent / 'sdkconfig.full').read_text(), sources)

    table = parse_binary((build / 'partition_table/partition-table.bin').read_bytes())
    if table != STOCK_TABLE or table != parse_csv((REPO / LAYOUT.table).read_text()):
        raise ValueError('MJSTG1 FULL requires the two original OTA slots')
    slot = app_slot_bytes(table)
    app = build / f'{PROJECT}.bin'
    ota = build / f'{PROJECT}-ota.bin'
    signed = app.read_bytes()
    if b'rvc.get_temp_log' in signed:
        raise ValueError('Unexpected 16.e1 diagnostic in the signed application')
    if len(signed) > slot:
        raise ValueError('Signed application exceeds the stock OTA slot')
    subprocess.run(['espsecure.py', 'verify_signature', '--version', '1', '--keyfile',
                    str(key.resolve()), str(app)], check=True, capture_output=True)

    # Decode using the same pinned CHIP tool used to build the envelope.
    sys.path.insert(0, str(Path(os.environ['ESP_MATTER_PATH']) / 'connectedhomeip/connectedhomeip/src/app'))
    import ota_image_tool
    _, _, _, header = ota_image_tool.parse_header(SimpleNamespace(image_file=ota))
    envelope = ota.read_bytes()
    identity = check_artifacts(signed, envelope, header, version, number, expected_project=PROJECT)
    return {**identity, 'model': 'mijia.vacuum.v2', 'project': PROJECT, 'profile': 'FULL',
            'partition_table': LAYOUT.table, 'signed_app_bytes': len(signed), 'ota_slot_bytes': slot,
            'slot_free_bytes': slot - len(signed), 'signature': 'valid', 'ota_payload': 'matches signed app',
            'app_sha256': hashlib.sha256(signed).hexdigest(), 'ota_sha256': hashlib.sha256(envelope).hexdigest(),
            'hardware_validation': 'not performed'}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, required=True)
    parser.add_argument('--tag', required=True)
    parser.add_argument('--key', type=Path, required=True)
    args = parser.parse_args()
    try:
        summary = verify(args.build, args.tag, args.key)
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        raise SystemExit(f'Robot release verification failed: {error}') from error
    report = json.dumps(summary, indent=2)
    (args.build / 'robot-verification.json').write_text(report + '\n')
    print(report)


if __name__ == '__main__':
    main()
