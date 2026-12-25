#!/usr/bin/env python3
"""Verify the actual build configuration, app signature and Matter OTA payload. No flashing."""
import argparse
import hashlib
import importlib.util
import struct
from release_policy import check_artifacts, repository_version
from size_budget import STOCK_SLOT_BYTES, budget, check_slot, linked_symbols, parse_size_summary
import storage_layout
import matter_clusters
import xiaomi_ble
from xiaomi_ota import write_xiaomi
import json
import os
from pathlib import Path
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--build', type=Path, default=Path('build-matter'))
parser.add_argument('--tag', help='Expected release tag; defaults to source version')
parser.add_argument('--key', type=Path, default=Path('ota-signing-key.pem'))
args = parser.parse_args()
version, number = repository_version()
if args.tag is not None and args.tag != 'v' + version:
    raise SystemExit('Verification tag differs from source version')
config = (args.build / 'sdkconfig.validated').read_text()
required = ['FREERTOS_UNICORE', 'ESPTOOLPY_FLASHSIZE_4MB', 'BT_NIMBLE_ENABLED', 'ENABLE_OTA_REQUESTOR',
            'SECURE_SIGNED_ON_UPDATE', 'SECURE_SIGNED_APPS_ECDSA_SCHEME',
            'FACTORY_COMMISSIONABLE_DATA_PROVIDER',
            'FACTORY_DEVICE_INSTANCE_INFO_PROVIDER', 'CHIP_OTA_IMAGE_BUILD']
for name in required:
    if f'CONFIG_{name}=y\n' not in config:
        raise SystemExit(f'Missing required effective config: {name}')
for name in ['BOOTLOADER_APP_ANTI_ROLLBACK', 'SECURE_BOOT', 'ENABLE_TEST_SETUP_PARAMS', 'EXAMPLE_COMMISSIONABLE_DATA_PROVIDER', 'EXAMPLE_DAC_PROVIDER']:
    if f'CONFIG_{name}=y\n' in config:
        raise SystemExit(f'Unexpected config: {name}')
# Off through a dependency, not through a line of sdkconfig.defaults (docs/SIZE_BUDGET.md).
# The file functions of mbedTLS need the directory functions of the VFS, which are
# not built. An option that is off this way is absent from the configuration, so
# tools/check-sdkconfig.py cannot hold it.
if 'CONFIG_MBEDTLS_FS_IO=y\n' in config:
    raise SystemExit('Unexpected config: MBEDTLS_FS_IO (CONFIG_VFS_SUPPORT_DIR must be off)')
# The original partition table of a 4 Pro has no MD5 entry.
if 'CONFIG_PARTITION_TABLE_MD5=y\n' in config:
    raise SystemExit('Unexpected config: PARTITION_TABLE_MD5 (the application would refuse the original table)')
for name, value in [('DEVICE_VENDOR_ID', '0xFFF2'), ('DEVICE_PRODUCT_ID', '0x8001')]:
    actual = next(line.split('=', 1)[1] for line in config.splitlines() if line.startswith(f'CONFIG_{name}='))
    if int(actual, 0) != int(value, 0): raise SystemExit(f'Wrong {name}')
# The storage layout: the configuration, the partition table the build produced and the table in
# the repository must all describe the manufacturer's layout, which the storage map was written
# for (docs/STORAGE_MAP.md).
layout = storage_layout.LAYOUT
problems = storage_layout.config_problems(layout, config)
if problems:
    raise SystemExit('Configuration does not match the storage layout:\n' + '\n'.join(problems))
repository = Path(__file__).resolve().parents[1]
try:
    table = storage_layout.parse_csv((repository / layout.table).read_text())
    built = storage_layout.parse_binary((args.build / 'partition_table' / 'partition-table.bin').read_bytes())
    storage_layout.check_places(layout, table)
    own_slot = storage_layout.app_slot_bytes(table)
except (OSError, ValueError) as error:
    raise SystemExit(f'Storage layout check failed: {error}')
if built != table:
    raise SystemExit(f'The image was not built against {layout.table}')
if table != storage_layout.STOCK_TABLE:
    raise SystemExit(f'{layout.table} is not the stock partition table')
# The MCU image store, where it is linked, fits the partition the layout gives it.
problems = storage_layout.mcu_store_problems(
    layout, table, (repository / storage_layout.MCU_STORE_HEADER).read_text())
if problems:
    raise SystemExit('MCU image store check failed:\n' + '\n'.join(problems))
# A new image must be confirmed or given up by something (docs/BOOT_HEALTH.md). The bootloader
# is the manufacturer's and promises nothing, so it is the application's own boot health check,
# which must be linked, together with the registration of the device record range.
map_text = (args.build / 'airpurifier_matter.map').read_text(errors='replace')
problems = storage_layout.boot_confirmation_problems(linked_symbols(
    map_text, set(storage_layout.APPLICATION_HEALTH_SYMBOLS + storage_layout.EXTERNAL_SYMBOLS)))
if problems:
    raise SystemExit('Boot confirmation check failed:\n' + '\n'.join(problems))
# Matter's storage is kept from filling up by a gate every NVS write passes through
# (main/matter_store_gate.c, docs/STORAGE_MAP.md): the linker must have put each of its wrappers
# in the image, and the reserve was computed for the fabric limit of this configuration (the
# limits that are not Kconfig options are static assertions in main/matter_lifecycle.cpp).
try:
    wrapped = storage_layout.gate_wrapped_symbols((repository / 'main/CMakeLists.txt').read_text())
except ValueError as error:
    raise SystemExit(f'Storage gate check failed: {error}')
missing = storage_layout.gate_link_problems(linked_symbols(
    map_text, set(wrapped) | {'__wrap_' + name for name in wrapped}))
if missing:
    raise SystemExit('The storage gate is not linked in front of: ' + ', '.join(missing))
problems = storage_layout.gate_config_problems(config)
if problems:
    raise SystemExit('The reserve of Matter storage was not computed for this configuration:\n' + '\n'.join(problems))
# The vendor's Bluetooth LE side stands in front of the NimBLE functions Matter advertises with
# (main/ble_coordinator.c, docs/XIAOMI_BLE.md). An image has all of it, behind its option, or
# none of it: without the option nothing may stand between Matter and NimBLE.
problems = xiaomi_ble.cmake_problems((repository / 'main/CMakeLists.txt').read_text())
problems += xiaomi_ble.link_problems(config, linked_symbols(map_text, set(xiaomi_ble.SYMBOLS)))
if problems:
    raise SystemExit('Bluetooth LE coordinator check failed:\n' + '\n'.join(problems))
if own_slot != STOCK_SLOT_BYTES:
    raise SystemExit(f'{layout.table} has {own_slot}-byte application slots; the budget expects {STOCK_SLOT_BYTES}')
app = args.build / 'airpurifier_matter.bin'
ota = args.build / 'airpurifier_matter-ota.bin'
# One image for the five models (docs/UNIFIED_IMAGE.md).
MODELS = ('zhimi.airpurifier.mb3', 'zhimi.airp.meb1', 'zhimi.airp.mb5', 'zhimi.airp.vb4', 'zhimi.airpurifier.za1')
absent = [model for model in MODELS if model.encode() + b'\0' not in app.read_bytes()]
if absent:
    raise SystemExit('Missing model identity: ' + ', '.join(absent))
if 'CONFIG_MCU_MIIO_EXT=y\n' not in config:
    raise SystemExit('Missing required effective config: MCU_MIIO_EXT')
# Where the factory data come from (docs/FACTORY_DATA.md): the unit's own record and the common
# test attestation chain. The chain, its key and the record generator must be in the image: by
# symbol, and for the key by its bytes in the binary.
spec = importlib.util.spec_from_file_location('common_attestation', repository / 'tools' / 'gen-common-attestation.py')
common_attestation = importlib.util.module_from_spec(spec)
spec.loader.exec_module(common_attestation)
common_key = common_attestation.parse((repository / 'main' / 'attestation_common_data.c').read_text()).get('dac_private_key')
problems = storage_layout.factory_data_problems(
    config, linked_symbols(map_text, set(storage_layout.ATTESTATION_SYMBOLS + storage_layout.RECORD_SYMBOLS)),
    app.read_bytes(), common_key)
if problems:
    raise SystemExit('Factory data check failed:\n' + '\n'.join(problems))
# The Matter data model the image can expose (tools/matter_clusters.py): the clusters and device
# types whose constructors are linked are the product's, and the implementations of the clusters
# no endpoint has are not in the image.
problems = matter_clusters.problems(map_text, 'CONFIG_MCU_MIIO_EXT=y\n' in config)
if problems:
    raise SystemExit('Matter cluster check failed:\n' + '\n'.join(problems))
linked_clusters, linked_device_types = matter_clusters.linked(map_text)
# The image must fit the application slot of the stock layout (docs/SIZE_BUDGET.md).
try:
    check_slot(app.stat().st_size)
except ValueError as error:
    raise SystemExit(str(error))
# The size-reduced formatter prints floating-point values only when these two are linked, and the
# JSON library prints and reads non-integer numbers through them.
if 'CONFIG_LIBC_NEWLIB_NANO_FORMAT=y\n' in config:
    missing = {'_printf_float', '_scanf_float'} - linked_symbols(map_text, {'_printf_float', '_scanf_float'})
    if missing:
        raise SystemExit('Floating-point formatting is not linked: ' + ', '.join(sorted(missing)))
verify = ['espsecure.py', 'verify_signature', '--version', '1', '--keyfile', str(args.key.resolve())]
subprocess.run(verify + [str(app)], check=True, capture_output=True)
tool = Path(os.environ['ESP_MATTER_PATH']) / 'connectedhomeip/connectedhomeip/src/app/ota_image_tool.py'
# Use the pinned SDK's TLV decoder, then validate all required release metadata.
ota_bytes = ota.read_bytes()
if len(ota_bytes) < 16:
    raise SystemExit('Truncated OTA header')
magic, total, header_size = struct.unpack_from('<IQI', ota_bytes)
if magic != 0x1BEEF11E or total != len(ota_bytes) or not 0 < header_size <= 1024 or 16 + header_size >= total:
    raise SystemExit('Invalid OTA fixed header')
spec = importlib.util.spec_from_file_location('chip_ota_image_tool', tool)
chip_ota = importlib.util.module_from_spec(spec)
spec.loader.exec_module(chip_ota)
header = chip_ota.TLVReader(ota_bytes[16:16 + header_size]).get()['Any']
identity = check_artifacts(app.read_bytes(), ota_bytes, header, version, number)
with tempfile.TemporaryDirectory() as temporary:
    tmp = Path(temporary)
    extracted = tmp / 'payload.bin'
    subprocess.run(['python3', str(tool), 'extract', str(ota), str(extracted)], check=True, capture_output=True)
    if extracted.read_bytes() != app.read_bytes(): raise SystemExit('OTA payload is not the signed application')
    corrupted = bytearray(app.read_bytes())
    corrupted[len(corrupted) // 2] ^= 1
    invalid = tmp / 'corrupted.bin'
    invalid.write_bytes(corrupted)
    if subprocess.run(verify + [str(invalid)], capture_output=True).returncode == 0:
        raise SystemExit('Corrupted image incorrectly passed signature verification')
sizes = parse_size_summary((args.build / 'size.txt').read_text())
summary = {**identity, 'models': list(MODELS), 'partition_table': layout.table,
           'registered_ranges': [f'{part.name} {part.offset:#x}+{part.size:#x}'
                                 for part in storage_layout.external_partitions(layout, table)],
           'boot_confirmation': 'application boot health check',
           'attestation': storage_layout.ATTESTATION_PROVIDER,
           'xiaomi_ble': 'coordinator linked' if xiaomi_ble.enabled(config) else 'not built',
           'matter_device_types': sorted(linked_device_types), 'matter_clusters': sorted(linked_clusters),
           'signed_app_bytes': app.stat().st_size, 'ota_slot_bytes': own_slot,
           'slot_free_bytes': own_slot - app.stat().st_size,
           **sizes, **budget(app.stat().st_size, sizes['raw_image_bytes']),
           'app_sha256': hashlib.sha256(app.read_bytes()).hexdigest(),
           'ota_sha256': hashlib.sha256(ota.read_bytes()).hexdigest(),
           'signature': 'valid', 'corrupted_signature': 'rejected', 'ota_payload': 'matches signed app',
           **write_xiaomi(app), 'hardware_validation': 'not performed'}
(args.build / 'verification.json').write_text(json.dumps(summary, indent=2) + '\n')
print(json.dumps(summary, indent=2))
