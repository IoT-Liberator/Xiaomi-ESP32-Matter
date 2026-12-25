"""The signing tool of this project's MCU firmware (tools/sign-mcu-image.py, tools/mcu_signature.py).

Keys are drawn for the test with the openssl command and deleted with it. With MCU_SIGNATURE_OUT
set, the test also leaves an image it signed and the public key's point there, for the store's own
test to verify with the firmware's code (tools/run-host-tests.sh): the two sides must agree.
"""
import contextlib
import hashlib
import importlib.util
import io
import os
import re
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import mcu_signature  # noqa: E402

spec = importlib.util.spec_from_file_location('sign_mcu_image', ROOT / 'tools' / 'sign-mcu-image.py')
cli = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cli)


def slot_image(length=0x1404, seed=3):
    """A packed slot image: erased reserved bytes, vectors, CRC."""
    body = bytearray(b'\xff' * 0x200 + struct.pack('<II', 0x20020000, 0x0800C209))
    body += bytes((seed * 31 + index * 7) & 0xFF for index in range(length - len(body)))
    struct.pack_into('<I', body, 4, length)
    struct.pack_into('<I', body, 0, mcu_signature.crc(bytes(body[8:])))
    return bytes(body)


def raw_file(product, seed=5, board=None):
    """A transfer file of Elite, 4, 4 Pro or Smartmi: vectors, payload with the board's name, sum, XOR and the outer CRC."""
    _, size, base, _ = mcu_signature.RAW[product]
    if product == 'meb1':
        size = 174797 - 12 + 6
    body = bytearray(struct.pack('<II', 0x20000930, base + 0x153A5)) + (board or product).encode() + b' stock-loader'
    body += bytes((seed + index * 13 + (index >> 9)) & 0xFF for index in range(size - 6 - len(body)))
    xor = 0
    for byte in body:
        xor ^= byte
    if product == 'meb1':
        body = struct.pack('<II', mcu_signature.crc(bytes(body)), len(body)) + body
    else:
        body += bytes((sum(body) & 0xFF, xor))
    return bytes(body) + struct.pack('<I', mcu_signature.crc(bytes(body)))


def recrc(image):
    image = bytearray(image)
    struct.pack_into('<I', image, 0, mcu_signature.crc(bytes(image[8:])))
    return bytes(image)


class SignatureTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory(prefix='mcu-signature-test-')
        base = Path(cls.directory.name)
        cls.keys = {}
        for name in ('ours', 'other'):
            private, public = base / f'{name}.pem', base / f'{name}.pub.pem'
            subprocess.run(('openssl', 'genpkey', '-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-256',
                            '-out', str(private)), check=True, capture_output=True)
            subprocess.run(('openssl', 'pkey', '-in', str(private), '-pubout', '-out', str(public)),
                           check=True, capture_output=True)
            cls.keys[name] = (private, public, mcu_signature.public_point(public))
        cls.ed25519 = base / 'ed25519.pem'
        subprocess.run(('openssl', 'genpkey', '-algorithm', 'ed25519', '-out', str(cls.ed25519)),
                       check=True, capture_output=True)

    @classmethod
    def tearDownClass(cls):
        cls.directory.cleanup()

    def sign(self, image=None, key='ours', version=(1, 2, 3, 4)):
        return mcu_signature.sign(image or slot_image(), self.keys[key][0], version)

    def test_a_signed_image_verifies_and_stays_a_slot_image(self):
        image = slot_image()
        signed = self.sign(image)
        self.assertEqual(len(signed), len(image))
        self.assertEqual(signed[0x200:], image[0x200:])
        self.assertEqual(signed[0x88:0x200], b'\xff' * 0x178)
        mcu_signature.check_slot(signed)
        self.assertEqual(mcu_signature.verify(signed, self.keys['ours'][2]), (1, 2, 3, 4))
        version, length, key_id, digest, _ = mcu_signature.fields(signed)
        self.assertEqual((length, key_id, digest), (len(image), mcu_signature.key_id(self.keys['ours'][2]),
                                                    hashlib.sha256(image[0x200:]).digest()))
        if os.environ.get('MCU_SIGNATURE_OUT'):
            out = Path(os.environ['MCU_SIGNATURE_OUT'])
            out.mkdir(parents=True, exist_ok=True)
            (out / 'signed.slot.bin').write_bytes(signed)
            (out / 'point.hex').write_text(self.keys['ours'][2].hex())

    def test_a_transfer_file_is_signed_whole_and_only_for_its_product(self):
        self.assertEqual({product: values[0] for product, values in mcu_signature.RAW.items()},
                         {'meb1': 2, 'mb5': 3, 'vb4': 4, 'za1': 5})  # PURIFIER_ID_ in main/purifier_profile.h
        for product, (kind, size, _, _) in mcu_signature.RAW.items():
            with self.subTest(product):
                file = raw_file(product)
                self.assertEqual(len(file), 174797 if product == 'meb1' else size)
                signed = mcu_signature.sign(mcu_signature.wrap_raw(product, file), self.keys['ours'][0], (1, 2, 3, 4), product)
                self.assertEqual(signed[0x200:], file)
                self.assertEqual(signed[0x00E], kind)
                self.assertEqual(mcu_signature.verify(signed, self.keys['ours'][2]), (1, 2, 3, 4))
                for other in {1, 2, 3, 4, 5} - {kind}:
                    with self.assertRaises(mcu_signature.SignatureError):
                        mcu_signature.verify(recrc(signed[:0x00E] + bytes([other]) + signed[0x00F:]), self.keys['ours'][2])
                for bad in (file[:-4], file[:900] + bytes([file[900] ^ 1]) + file[901:], file[:-1] + bytes([file[-1] ^ 1])):
                    with self.assertRaises(mcu_signature.SignatureError):
                        mcu_signature.wrap_raw(product, bad)
                with tempfile.TemporaryDirectory() as directory:
                    source, out = Path(directory) / 'file.bin', Path(directory) / 'signed.bin'
                    source.write_bytes(file)
                    with contextlib.redirect_stdout(io.StringIO()):
                        self.assertEqual(cli.main(['sign', '--product', product, '--key', str(self.keys['ours'][0]),
                                                   '--version', '1.2.3+4', str(source), str(out)]), 0)
                    self.assertEqual(out.read_bytes()[0x200:], file)
                if os.environ.get('MCU_SIGNATURE_OUT'):
                    out = Path(os.environ['MCU_SIGNATURE_OUT'])
                    out.mkdir(parents=True, exist_ok=True)
                    (out / f'signed.{product}.bin').write_bytes(signed)
        # 4 and 4 Pro files are alike but for the board's name.
        for board in ('vb4', 'none'):
            with self.assertRaisesRegex(mcu_signature.SignatureError, 'not for mb5'):
                mcu_signature.wrap_raw('mb5', raw_file('mb5', board=board))

    def test_what_the_firmware_refuses_is_refused_here(self):
        signed = self.sign()
        other = self.keys['other'][2]
        cases = {
            'unsigned': (slot_image(), 'no signature block'),
            'one bit of s': (recrc(signed[:0x87] + bytes([signed[0x87] ^ 1]) + signed[0x88:]), 'does not verify'),
            'one bit of the version': (recrc(signed[:0x10] + bytes([signed[0x10] ^ 1]) + signed[0x11:]),
                                       'does not verify'),
            'the code changed': (recrc(signed[:0x300] + bytes([signed[0x300] ^ 1]) + signed[0x301:]),
                                 'not the one the signature names'),
            'cut short': (recrc(signed[:4] + struct.pack('<I', len(signed) - 0x100) + signed[8:-0x100]),
                          'signature is for'),
            'signature cut short': (recrc(signed[:0x68] + b'\xff' * 0x20 + signed[0x88:]), 'does not verify'),
            'empty signature': (recrc(signed[:0x48] + bytes(0x40) + signed[0x88:]), 'signature is empty'),
            'a reserved byte': (recrc(signed[:0x1FF] + b'\0' + signed[0x200:]), 'not erased'),
            'CRC': (signed[:0x100] + bytes([signed[0x100] ^ 1]) + signed[0x101:], 'slot CRC'),
        }
        for name, (image, message) in cases.items():
            with self.subTest(name), self.assertRaisesRegex(mcu_signature.SignatureError, message):
                mcu_signature.verify(image, self.keys['ours'][2])
        with self.assertRaisesRegex(mcu_signature.SignatureError, 'another key'):
            mcu_signature.verify(signed, other)
        # Another key's signature with our key id still fails on the curve.
        foreign = bytearray(self.sign(key='other'))
        foreign[0x20:0x28] = mcu_signature.key_id(self.keys['ours'][2])
        with self.assertRaisesRegex(mcu_signature.SignatureError, 'does not verify'):
            mcu_signature.verify(recrc(bytes(foreign)), self.keys['ours'][2])

    def test_signing_takes_only_a_packed_image_and_a_p256_key(self):
        with self.assertRaisesRegex(mcu_signature.SignatureError, 'not erased'):
            self.sign(self.sign())
        with self.assertRaisesRegex(mcu_signature.SignatureError, 'slot CRC'):
            self.sign(slot_image()[:-4] + b'\0\0\0\0')
        with self.assertRaisesRegex(mcu_signature.SignatureError, 'not a P-256 key'):
            mcu_signature.sign(slot_image(), self.ed25519, (1, 0, 0, 0))
        with self.assertRaisesRegex(mcu_signature.SignatureError, 'not a P-256 key'):
            mcu_signature.public_point(self.ed25519, private=True)
        for text, version in (('1.2.3', (1, 2, 3, 0)), ('0.4.0+17', (0, 4, 0, 17))):
            self.assertEqual(mcu_signature.parse_version(text), version)
        for text in ('1.2', '1.2.3.4', 'a.b.c', '70000.0.0', '1.2.3+x'):
            with self.subTest(text), self.assertRaises(mcu_signature.SignatureError):
                mcu_signature.parse_version(text)

    def test_the_command_line(self):
        base = Path(self.directory.name)
        unsigned, signed, source = base / 'app.slot.bin', base / 'app.signed.slot.bin', base / 'key.c'
        unsigned.write_bytes(slot_image())
        private, public, point = self.keys['ours']
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(cli.main(['sign', '--key', str(private), '--version', '0.4.0+17', str(unsigned),
                                       str(signed)]), 0)
            self.assertEqual(cli.main(['verify', '--public-key', str(public), str(signed)]), 0)
            self.assertEqual(cli.main(['verify', '--public-key', str(self.keys['other'][1]), str(signed)]), 1)
            self.assertEqual(cli.main(['verify', '--public-key', str(public), str(unsigned)]), 1)
            self.assertEqual(cli.main(['c-source', str(public), str(source)]), 0)
            self.assertEqual(cli.main(['point', str(public)]), 0)
        self.assertIn('version 0.4.0+17', out.getvalue())
        self.assertIn(point.hex(), out.getvalue())
        # Nothing printed is the private key.
        self.assertNotIn('PRIVATE', out.getvalue())
        text = source.read_text()
        self.assertIn('const uint8_t stm32_update_signing_key[STM32_UPDATE_KEY_BYTES]', text)
        self.assertEqual(bytes(int(byte, 16) for byte in re.findall(r'0x([0-9a-f]{2})', text)), point)


    def test_a_bench_key_lives_outside_the_repository(self):
        bench = Path(self.directory.name) / 'bench'
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(cli.main(['keygen', str(bench)]), 0)
            # Never overwritten.
            self.assertEqual(cli.main(['keygen', str(bench)]), 1)
        private, public = bench / 'mcu-bench.pem', bench / 'mcu-bench.pub.pem'
        self.assertEqual(private.stat().st_mode & 0o777, 0o600)
        self.assertEqual(bench.stat().st_mode & 0o777, 0o700)
        point = mcu_signature.public_point(public)
        self.assertEqual(mcu_signature.public_point(private, private=True), point)
        self.assertIn(mcu_signature.key_id(point).hex(), out.getvalue())
        self.assertNotIn('PRIVATE', out.getvalue())
        signed = mcu_signature.sign(slot_image(), private, (0, 1, 0, 0))
        self.assertEqual(mcu_signature.verify(signed, point), (0, 1, 0, 0))
        # Inside the working tree a private key is refused, for keygen and for sign.
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()) as err:
            self.assertEqual(cli.main(['keygen', str(ROOT / 'build' / 'bench-key')]), 1)
            image = Path(self.directory.name) / 'bench.slot.bin'
            image.write_bytes(slot_image())
            self.assertEqual(cli.main(['sign', '--key', str(ROOT / 'mcu-bench.pem'), '--version', '0.1.0',
                                       str(image), str(image) + '.signed']), 1)
        self.assertIn('inside the repository', err.getvalue())
        self.assertFalse((ROOT / 'build' / 'bench-key').exists())


if __name__ == '__main__':
    unittest.main()
