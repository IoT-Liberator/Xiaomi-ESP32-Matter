#!/usr/bin/env python3
"""Catalog of the ESP32 product models and the MCU firmware each one keeps.

Every image speaks MIIO. mcu_firmware is "rust" when the MCU runs our
firmware and the image also speaks the MIIO extensions (service 91), and
"stock" when the MCU keeps stock firmware. A stock model must not get the
MIIO extensions or any MCU-update
code. The MCU-update sender belongs to the MIIO side and may be linked on a
rust model, because that payload carries an MCU image. It is not required.
"""
import argparse
import sys
from collections import namedtuple

Model = namedtuple('Model', ('id', 'device_class', 'mcu_firmware'))

CLASSES = ('purifier', 'humidifier', 'fan', 'vacuum')
FIRMWARES = ('rust', 'stock')

# Model id, device class, mcu firmware. Nothing else belongs in this table.
_ROWS = (
    ('zhimi.airpurifier.mb3', 'purifier', 'rust'),
    ('zhimi.airpurifier.va1', 'purifier', 'rust'),
    ('zhimi.airp.mb5', 'purifier', 'rust'),
    ('zhimi.airp.mb5a', 'purifier', 'rust'),
    ('zhimi.airp.vb4', 'purifier', 'rust'),
    ('zhimi.airp.meb1', 'purifier', 'rust'),
    ('zhimi.airpurifier.za1', 'purifier', 'rust'),
    ('zhimi.humidifier.ca4', 'humidifier', 'rust'),
    ('deerma.humidifier.jsq5', 'humidifier', 'rust'),
    ('zhimi.airp.mb4a', 'purifier', 'stock'),
    ('zhimi.airpurifier.mb4', 'purifier', 'stock'),
    ('zhimi.airp.rmb1', 'purifier', 'stock'),
    ('dmaker.fan.p18', 'fan', 'stock'),
    ('dmaker.fan.1c', 'fan', 'stock'),
    ('dmaker.fan.p33', 'fan', 'stock'),
    ('mijia.vacuum.v2', 'vacuum', 'stock'),
)


def load_models(rows):
    seen = set()
    models = []
    for model_id, device_class, mcu_firmware in rows:
        if not model_id or model_id in seen:
            raise ValueError(f'duplicate or empty model id {model_id!r}')
        if device_class not in CLASSES:
            raise ValueError(f'unknown device class {device_class!r} for {model_id}')
        if mcu_firmware not in FIRMWARES:
            raise ValueError(f'unknown mcu firmware {mcu_firmware!r} for {model_id}')
        seen.add(model_id)
        models.append(Model(model_id, device_class, mcu_firmware))
    return tuple(models)


MODELS = load_models(_ROWS)
BY_ID = {model.id: model for model in MODELS}


def get(model_id):
    try:
        return BY_ID[model_id]
    except KeyError:
        raise KeyError(f'unknown model {model_id}') from None


# The image built with the MIIO extensions also carries the Matter endpoints of the Auto curve profiles
# (docs/AUTO_CURVE.md, "Matter endpoints"): Scenes Management on two of them and 13 endpoints
# (tools/storage_layout.py, GATE_KCONFIG_EXT). Groups per endpoint stay at the SDK's 4: CHIP
# refuses to build with fewer than 4 groups per group endpoint. To fit the stock slot, the image
# prints no log lines of connectedhomeip (docs/SIZE_BUDGET.md, "Profile endpoints in the 3H
# image"); its own and ESP-IDF's error lines stay. ESP-IDF's table of error names is left out as
# well (docs/SIZE_BUDGET.md, "Xiaomi BLE provisioning"): an error line shows the number only.
# The vendor's Bluetooth LE side is in it, for parity with the stock firmware (docs/DECISIONS.md,
# 2026-12-11): with the log at ERROR the slot holds it.
EXT_KCONFIG = ('CONFIG_MCU_MIIO_EXT=y\n'
                 'CONFIG_SUPPORT_SCENES_CLUSTER=y\n'
                 'CONFIG_ESP_MATTER_MAX_DYNAMIC_ENDPOINT_COUNT=13\n'
                 'CONFIG_CHIP_LOG_DEFAULT_LEVEL_NONE=y\n'
                 '# CONFIG_CHIP_LOG_DEFAULT_LEVEL_ERROR is not set\n'
                 '# CONFIG_ESP_ERR_TO_NAME_LOOKUP is not set\n'
                 'CONFIG_XIAOMI_BLE=y\n')


def kconfig_text(model_id):
    """sdkconfig fragment for this model, one assignment per line."""
    model = get(model_id)
    if model.mcu_firmware == 'rust':
        return EXT_KCONFIG
    return '# CONFIG_MCU_MIIO_EXT is not set\n'


def list_text():
    return ''.join(f'{model.id} {model.device_class} {model.mcu_firmware}\n' for model in MODELS)


def show_text(model_id):
    model = get(model_id)
    return f'model: {model.id}\nclass: {model.device_class}\nmcu_firmware: {model.mcu_firmware}\n'


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='command', required=True)
    sub.add_parser('list', help='print every model')
    show = sub.add_parser('show', help='print one model')
    show.add_argument('model')
    kconfig = sub.add_parser('kconfig', help='print the sdkconfig lines for one model')
    kconfig.add_argument('model')
    args = parser.parse_args(argv)
    try:
        if args.command == 'list':
            text = list_text()
        elif args.command == 'show':
            text = show_text(args.model)
        else:
            text = kconfig_text(args.model)
    except KeyError as error:
        parser.error(str(error))
    sys.stdout.write(text)
    return 0


if __name__ == '__main__':
    sys.exit(main())
