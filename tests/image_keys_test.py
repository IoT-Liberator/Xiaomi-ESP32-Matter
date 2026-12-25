"""tools/check-image-keys.py: only the keys inside the image count."""
import importlib.util
from pathlib import Path
import sys
import unittest

TOOLS = Path(__file__).resolve().parents[1] / 'tools'
sys.path.insert(0, str(TOOLS))
spec = importlib.util.spec_from_file_location('check_image_keys', TOOLS / 'check-image-keys.py')
check_image_keys = importlib.util.module_from_spec(spec)
spec.loader.exec_module(check_image_keys)

OTA, MCU, OTHER = (bytes([4]) + bytes([value]) * 64 for value in (1, 2, 3))


class ImageKeysTest(unittest.TestCase):
    def test_the_right_keys_pass(self):
        self.assertEqual(check_image_keys.problems(b'a' + OTA[1:] + b'b' + MCU + b'c', OTA, MCU), [])
        self.assertEqual(check_image_keys.problems(b'a' + OTA[1:], OTA), [])

    def test_another_key_is_named(self):
        self.assertEqual(len(check_image_keys.problems(OTHER[1:] + MCU, OTA, MCU)), 1)
        self.assertEqual(len(check_image_keys.problems(OTA[1:] + OTHER, OTA, MCU)), 1)
        self.assertEqual(len(check_image_keys.problems(OTHER, OTA, MCU)), 2)


if __name__ == '__main__':
    unittest.main()
