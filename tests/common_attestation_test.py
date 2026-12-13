"""The common test attestation chain of the stock layout (main/attestation_common_data.c).

Checked from the committed file alone, with the openssl command: the chain is what its comments
say and nothing in it is for another vendor, product or authority. With the pinned SDK at hand
(THREEH_CHIP_SDK, or ESP_MATTER_PATH as the firmware build has it) the file must also be exactly
what tools/gen-common-attestation.py derives from it; CI runs that after installing the SDK.
"""
import hashlib
import importlib.util
import os
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('common_attestation', ROOT / 'tools' / 'gen-common-attestation.py')
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)

DATA = ROOT / 'main' / 'attestation_common_data.c'


def sdk():
    explicit = os.environ.get('THREEH_CHIP_SDK')
    if explicit:
        return Path(explicit)
    matter = os.environ.get('ESP_MATTER_PATH')
    return Path(matter) / 'connectedhomeip' / 'connectedhomeip' if matter else None


class CommonAttestationTest(unittest.TestCase):
    def setUp(self):
        self.text = DATA.read_text()
        self.parts = tool.parse(self.text)
        self.vendor, self.product = tool.project_ids((ROOT / 'sdkconfig.defaults').read_text())

    def test_the_committed_chain_is_the_test_chain_for_this_product(self):
        self.assertEqual((self.vendor, self.product), ('FFF2', '8001'))
        self.assertEqual(set(self.parts), {'dac', 'pai', 'cd', 'dac_public_key', 'dac_private_key'})
        self.assertEqual(tool.check(self.parts, self.vendor, self.product), [])
        self.assertEqual(tool.subject_ids(self.parts['dac']), ('FFF2', '8001'))
        self.assertEqual(tool.subject_ids(self.parts['pai']), ('FFF2', '8001'))
        # The intermediate names the SDK's test authority as its issuer, by key identifier.
        self.assertEqual(tool.key_id(self.parts['pai'], 'authority'), tool.TEST_PAA_SUBJECT_KEY_ID)
        self.assertEqual(tool.key_id(self.parts['dac'], 'authority'), tool.key_id(self.parts['pai'], 'subject'))

    def test_the_file_says_what_it_holds(self):
        for name in ('dac', 'pai', 'cd', 'dac_public_key'):
            self.assertIn(hashlib.sha256(self.parts[name]).hexdigest(), self.text, name)
        self.assertIn(tool.TEST_PAA_SHA256, self.text)
        # The statement the owner asked for, where nobody reading the key can miss it.
        head = self.text.split('#include', 1)[0]
        for phrase in ('THE PRIVATE KEY BELOW IS PUBLIC', 'COMMON TO ALL UNITS', 'never which unit',
                       'must never be replaced by, or signed under, a production one'):
            self.assertIn(phrase, head)
        self.assertIn('Private key of the device attestation certificate. Public knowledge', self.text)
        # The digest of the private key is not advertised, and the authority is not in the image.
        self.assertNotIn(hashlib.sha256(self.parts['dac_private_key']).hexdigest(), self.text)
        self.assertNotIn('attestation_common_paa', self.text)
        version = __import__('json').loads((ROOT / 'sdk-versions.json').read_text())['connectedhomeip']['commit']
        self.assertIn(version, head)
        # Formatting is the tool's: the lint must not rewrite the arrays.
        self.assertIn('/* clang-format off */', self.text)
        self.assertLessEqual(max(len(line) for line in self.text.splitlines()), 100)

    def test_a_chain_that_is_anything_else_is_refused(self):
        def changed(name, index, value=None):
            parts = dict(self.parts)
            data = bytearray(parts[name])
            data[index] = data[index] ^ 1 if value is None else value
            parts[name] = bytes(data)
            return parts
        check = lambda parts, vendor='FFF2', product='8001': tool.check(parts, vendor, product)  # noqa: E731
        # Another vendor or product than the image's.
        self.assertTrue(check(self.parts, vendor='FFF1'))
        self.assertTrue(check(self.parts, product='8002'))
        # A key that is not the certificate's, in either half.
        self.assertTrue(check(changed('dac_private_key', 5)))
        self.assertTrue(check(changed('dac_public_key', 40)))
        # A certificate that was altered after it was signed (the last byte is in the signature).
        self.assertTrue(check(changed('dac', len(self.parts['dac']) - 1)))
        # A device certificate under another intermediate: the intermediate as its own leaf.
        swapped = dict(self.parts, dac=self.parts['pai'])
        self.assertTrue(check(swapped))
        # A declaration for another product.
        content = tool.declaration_content(self.parts['cd'])
        self.assertTrue(tool.declaration_covers(content, 'FFF2', '8001'))
        self.assertFalse(tool.declaration_covers(content, 'FFF2', '8002'))
        self.assertFalse(tool.declaration_covers(content, 'FFF1', '8001'))
        # An authority that is not the SDK's test authority, whatever it signed.
        self.assertIn('The authority is not the SDK test authority',
                      tool.check(self.parts, 'FFF2', '8001', authority_der=self.parts['pai']))
        # Truncated or malformed key material is not a key.
        self.assertTrue(check(dict(self.parts, dac_private_key=self.parts['dac_private_key'][:31])))
        with self.assertRaises(ValueError):
            tool.raw_key(b'\x30' * 121)

    def test_the_tool_writes_what_it_reads(self):
        commit = re.search(r'connectedhomeip ([0-9a-f]{40})', self.text).group(1)
        self.assertEqual(tool.render(self.parts, self.vendor, self.product, commit), self.text)

    def test_the_committed_file_is_what_the_pinned_sdk_yields(self):
        root = sdk()
        if root is None or not (root / tool.ATTESTATION).is_dir():
            self.skipTest('no connectedhomeip checkout at hand; CI checks this after installing the SDK')
        parts, authority = tool.from_sdk(root, self.vendor, self.product)
        self.assertEqual(tool.check(parts, self.vendor, self.product, authority), [])
        self.assertEqual(parts, self.parts)


if __name__ == '__main__':
    unittest.main()
