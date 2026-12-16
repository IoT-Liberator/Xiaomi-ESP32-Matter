"""Model the flash *after* OTA delivery using the verified packages and synthetic flash."""

import struct
import zlib


def common_application(matter, xiaomi, signed):
    """Check both envelopes against the same independently verified application."""
    if len(matter) < 16:
        raise ValueError("truncated Matter package")
    magic, size, tlv_size = struct.unpack_from("<IQI", matter)
    if magic != 0x1BEEF11E or size != len(matter) or not tlv_size:
        raise ValueError("invalid Matter package")
    application = matter[16 + tlv_size :]
    if not application or application != signed or xiaomi[:-4] != application:
        raise ValueError("different OTA applications")
    if zlib.crc32(xiaomi, 0xFFFFFFFF) != 0xFFFFFFFF:
        raise ValueError("wrong Xiaomi checksum")
    return application


def stage_second_slot(flash, app):
    """Stage an equivalent first boot of ota_1. Never access a physical device.

    Mirror esp_ota_select_entry_t from ESP-IDF and partitions-stock.csv. The
    original image remains in ota_0 so that fallback is observable in the boot log.
    """
    matter = app.with_name(f"{app.stem}-ota.bin")
    xiaomi = app.with_name(f"{app.stem}-xiaomi.bin")
    payload = common_application(
        matter.read_bytes(), xiaomi.read_bytes(), app.read_bytes()
    )
    if len(payload) > 0x160000:
        raise ValueError("application exceeds ota_1")
    image = bytearray(flash.read_bytes())
    image[0x170000 : 0x170000 + len(payload)] = payload
    for sector, sequence, state in ((0xD000, 1, 2), (0xE000, 2, 0)):
        # ota_0 valid, ota_1 new. The bootloader checks the CRC of ota_seq only.
        seq_crc = zlib.crc32(struct.pack("<I", sequence), 0xFFFFFFFF)
        struct.pack_into(
            "<I20sII", image, sector, sequence, b"\xff" * 20, state, seq_crc
        )
    flash.write_bytes(image)
