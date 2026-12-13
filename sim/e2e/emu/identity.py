"""Synthetic unit for the esp-emu end-to-end simulation: eFuse identity and stock-style settings.

Nothing here is a real unit's: the MAC, the device id, the key and the LAN token are made up and
say so (SYNTHETIC_*). The layouts are the ones the firmware reads: the Xiaomi record in eFuse
BLOCK3 (main/xiaomi_identity.c, xiaomi_factory.c) and the stock `minvs` log that the first-start
migration imports (docs/STORAGE_MAP.md, "What `minvs` holds"). Standard library only.
"""
import struct

SYNTHETIC_MAC = bytes.fromhex('02534d4f4b45')        # locally administered: "\x02SMOKE"
SYNTHETIC_DID = 100000001
# Mixed bits, as the validator wants; the last byte is chosen below so that one CRC byte in the eFuse
# satisfies both readers (see _key).
_KEY_PREFIX = bytes.fromhex('5ea3c1d70f9b2468ace13579bdf024')
SYNTHETIC_TOKEN = '0123456789abcdef0123456789abcdef'
MODEL = 'zhimi.airpurifier.mb3'


def _xiaomi_crc(data):
    crc = 0
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = ((crc << 1) ^ (0xD5 if crc & 0x80 else 0)) & 0xFF
    return crc


def _idf_mac_crc(mac):
    """esp_rom_efuse_mac_address_crc8: reflected polynomial 0x8C over the MAC alone. ESP-IDF's
    esp_efuse_mac_get_default() checks the MAC's CRC byte with it and fails with ESP_ERR_INVALID_CRC."""
    crc = 0
    for byte in mac:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ 0x8C if crc & 1 else crc >> 1
    return crc


def _key(mac, did):
    """The synthetic key whose last byte makes Xiaomi's CRC over MAC, DID and key (the firmware's
    reader, polynomial 0xD5) equal ESP-IDF's CRC of the MAC (polynomial 0x8C): the eFuse has one CRC
    byte and both readers look at it. Found by search, so it is the same on every run."""
    want = _idf_mac_crc(mac)
    for last in range(256):
        key = _KEY_PREFIX + bytes([last])
        if _xiaomi_crc(mac + did.to_bytes(8, 'big') + key) == want:
            return key
    raise AssertionError('no key byte makes the two CRCs agree')


SYNTHETIC_KEY = _key(SYNTHETIC_MAC, SYNTHETIC_DID)


def efuse_image(mac=SYNTHETIC_MAC, did=SYNTHETIC_DID, key=None):
    """The 124-byte ESP32 eFuse file for esp-emu's `--efuse` (QEMU layout: BLK0 seven words, then
    BLK1 to BLK3): silicon revision 3.0 as esp-emu's own tools/make-efuse.py writes it, the
    synthetic MAC, and the Xiaomi record in BLOCK3: DID (big-endian, 8 bytes) and key (16 bytes)."""
    key = _key(mac, did) if key is None else key
    block = did.to_bytes(8, 'big') + key
    assert _xiaomi_crc(mac + block) == _idf_mac_crc(mac), 'the two readers would see different CRCs'
    blk0 = [0] * 7
    blk0[1] = int.from_bytes(mac[2:6], 'big')
    # One CRC byte, two readers: Xiaomi's over MAC, DID and key, and IDF's over the MAC alone. The key's
    # last byte makes them the same value.
    blk0[2] = _xiaomi_crc(mac + block) << 16 | int.from_bytes(mac[0:2], 'big')
    blk0[4] = 50 | 0b10001 << 8                       # CLK8M_FREQ and ADC_VREF of the Dormitor unit
    # Chip traits of the Dormitor unit (ESP32-S0WD, one core, rev1, no encryption or secure boot).
    # CODING_SCHEME stays NONE: esp-emu 1.5.0 does not model 3/4, and with it set the application
    # fails UART1 initialisation; the 24 useful bytes of BLK1-3 are stored decoded.
    blk0[3] = 1 | 3 << 9 | 1 << 13 | 1 << 15          # DISABLE_APP_CPU, CHIP_PACKAGE 3, CPU_FREQ_RATED, CHIP_VER_REV1
    blk0[6] = 1 << 2                                  # CONSOLE_DEBUG_DISABLE
    blk0[5] = 1 << 20                                 # CHIP_VER_REV2: with REV1 and the emulator's APB bit, v3
    return struct.pack('<7I', *blk0) + bytes(64) + block + bytes(32 - len(block))


def _crc32(crc, data):
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ (0xEDB88320 & (0 - (crc & 1)))
    return crc


def minvs_image(ssid, password, size=0x4000, token=SYNTHETIC_TOKEN, region='de', *, model=MODEL):
    """The stock firmware's `minvs` partition as an append-only log of records, holding what the
    migration takes: the model, the LAN token, the network, the Cloud region. No account: the Cloud
    switch stays off."""
    records = [('ot_config.psm_model', model.encode()), ('ot_config.psm_token', token.encode()),
               ('ot_config.uid', b''), ('ot_config.gmt_offset', b'0'),
               ('ot_config.country_domain', region.encode()),
               ('network.ssid', ssid.encode()), ('network.password', password.encode())]
    out = bytearray()
    for number, (name, value) in enumerate(records, 1):
        name_bytes = name.encode()
        header = bytearray(b'\x55\xaa\xff\xff' + b'\xff' * 4 + struct.pack('<HHB', len(value), number, len(name_bytes))
                           + b'\xff' * 3)
        crc = _crc32(_crc32(0, name_bytes), value)
        crc = _crc32(crc, bytes(header))
        header[4:8] = struct.pack('<I', crc)
        out += header + name_bytes + value
    assert len(out) <= size
    return bytes(out) + b'\xff' * (size - len(out))
