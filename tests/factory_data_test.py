"""Rules of the factory data that are properties of the sources, not of a run.

Where the random numbers of the record come from, that nothing of the record reaches a log, that
the onboarding payload has one way out, and what a unit reports about itself. A lint over this
project's sources: it does not see through macros or into the SDK.
"""
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]
MAIN = ROOT / 'main'
COMMENT = re.compile(r'//[^\n]*|/\*.*?\*/', re.DOTALL)


def code(name):
    """A source of main/ without its comments."""
    return COMMENT.sub('', (MAIN / name).read_text())


def function(text, signature):
    """Body of the function whose definition starts with `signature`."""
    start = text.index(signature)
    brace = text.index('{', start)
    depth = 0
    for position in range(brace, len(text)):
        depth += {'{': 1, '}': -1}.get(text[position], 0)
        if depth == 0:
            return text[brace:position + 1]
    raise AssertionError(signature)


class EntropyTest(unittest.TestCase):
    def test_the_generator_is_read_in_one_place_behind_the_bracket(self):
        entropy = code('factory_entropy.c')
        self.assertEqual(len(re.findall(r'\besp_fill_random\s*\(', entropy)), 1)
        self.assertNotRegex(entropy, r'\b(esp_random|bootloader_fill_random|getrandom|getentropy|rand|random)\s*\(')
        fill = function(entropy, 'bool factory_entropy_fill(')
        # Refused before the generator is touched when no bracket is open.
        self.assertRegex(fill, r'^\{\s*if \(!bracket_open \|\| !out\)\s*return false;\s*esp_fill_random\(out, size\);')
        opened = function(entropy, 'bool factory_entropy_open(')
        # The source is switched on only with both radios absent, and the bracket then counts as open.
        self.assertRegex(opened, r'esp_wifi_get_mode\(&mode\) != ESP_ERR_WIFI_NOT_INIT \|\|\s*'
                                 r'esp_bt_controller_get_status\(\) != ESP_BT_CONTROLLER_STATUS_IDLE\)\s*return false;'
                                 r'\s*bootloader_random_enable\(\);\s*bracket_open = true;')
        closed = function(entropy, 'void factory_entropy_close(')
        self.assertRegex(closed, r'bootloader_random_disable\(\);\s*bracket_open = false;')
        self.assertEqual(entropy.count('bootloader_random_enable('), 1)
        self.assertEqual(entropy.count('bootloader_random_disable('), 1)

    def test_the_record_has_no_other_source_of_values(self):
        record = code('factory_record.c')
        self.assertNotRegex(record, r'\b(esp_random|esp_fill_random|bootloader_fill_random|getrandom|getentropy|rand|'
                                    r'random|srand|time|esp_timer_get_time|esp_read_mac|mbedtls_\w+)\s*\(')
        draw = function(record, 'static bool draw(')
        self.assertEqual(len(re.findall(r'factory_entropy_fill\(', draw)), 4)
        self.assertEqual(len(re.findall(r'factory_entropy_fill\(', record)), 4)
        # Passcode, discriminator, salt and unique id all come from draw(); the verifier from them.
        generate = function(record, 'static factory_record_status_t generate(')
        self.assertRegex(generate, r'^\{\s*if \(!draw\(record\)\)\s*return FACTORY_RECORD_ENTROPY;')
        self.assertLess(generate.index('draw(record)'), generate.index('factory_record_compute_verifier('))
        self.assertEqual(len(re.findall(r'\bgenerate\(', record)), 3)  # the definition, create() and renew()
        create = function(record, 'static factory_record_status_t create(')
        self.assertLess(create.index('generate(record)'), create.index('store(handle, FACTORY_RECORD_KEY'))
        renew = function(record, 'static factory_record_status_t renew(')
        self.assertLess(renew.index('generate(candidate)'), renew.index('store(handle, FACTORY_RECORD_NEXT_KEY'))
        # A seal is written in one place, under a key that holds none (docs/FACTORY_DATA.md,
        # "Replacing the record"): never over another seal.
        self.assertEqual(record.count('nvs_set_blob(handle, key, seal,'), 1)
        self.assertIn('nvs_set_blob(handle, key, seal,', function(record, 'static bool store('))
        self.assertEqual(sorted(re.findall(r'\bstore\(handle, (\w+)', record)),
                         ['FACTORY_RECORD_KEY', 'FACTORY_RECORD_KEY', 'FACTORY_RECORD_NEXT_KEY'])
        adopt = function(record, 'static factory_record_status_t adopt(')
        self.assertRegex(adopt, r'^\{\s*if \(!erase\(handle, FACTORY_RECORD_KEY\)\)\s*return FACTORY_RECORD_STORAGE;'
                                r'\s*if \(!store\(handle, FACTORY_RECORD_KEY, candidate\)\)')
        self.assertLess(adopt.index('store(handle, FACTORY_RECORD_KEY'), adopt.index('erase(handle, FACTORY_RECORD_NEXT_KEY'))
        ensure = function(record, 'factory_record_status_t factory_record_ensure(')
        self.assertRegex(ensure, r'if \(absent && complete\)\s*status = adopt\(handle, &candidate, &record\);[^;]*'
                                 r'else if \(absent\)\s*status = create\(handle, &record\);\s*'
                                 r'else if \(status == FACTORY_RECORD_READY && requested && asked == crc\)\s*'
                                 r'status = renew\(handle, &record, &candidate, complete\);')
        self.assertEqual(record.count('create(handle'), 1)
        self.assertEqual(record.count('renew(handle'), 1)
        self.assertEqual(len(re.findall(r'\*absent = true;', record)), 1)
        load = function(record, 'static factory_record_status_t load(')
        self.assertRegex(load, r'if \(error == ESP_ERR_NVS_NOT_FOUND\) \{\s*\*absent = true;')

    def test_the_bracket_is_held_by_the_start_step_alone(self):
        users = [path.name for path in MAIN.glob('*.c*')
                 if re.search(r'factory_entropy_(open|close)\s*\(', COMMENT.sub('', path.read_text()))]
        self.assertEqual(sorted(users), ['factory_entropy.c', 'factory_record.c'])
        start = function(code('factory_record.c'), 'factory_record_status_t factory_record_start(')
        order = [start.index(word) for word in ('factory_entropy_open()', 'factory_record_ensure(', 'self_check()',
                                                'factory_entropy_close()')]
        self.assertEqual(order, sorted(order))
        # The record step is the first thing the Matter start does: before the node, the Wi-Fi broker
        # and the stack, which bring the radio up.
        runtime = function(code('matter_runtime.cpp'), 'extern "C" bool matter_runtime_start()')
        self.assertRegex(runtime, r'^\{\s*if \(!matter_factory_ready\(\)\)\s*return false;')
        self.assertEqual(code('matter_runtime.cpp').count('matter_factory_ready('), 1)
        ready = function(code('matter_factory.cpp'), 'extern "C" bool matter_factory_ready()')
        self.assertLess(ready.index('factory_record_start(&instance, self_check)'),
                        ready.index('esp_matter::set_custom_dac_provider(&attestation)'))


class StoragePlaceTest(unittest.TestCase):
    def test_the_record_is_written_to_the_factory_partition_alone(self):
        """The storage gate (main/matter_store_gate.c) weighs writes to the partition of Matter's
        key-value store and passes every other partition through. The record must be in another
        partition, and the firmware must reach NVS for it by that role alone."""
        import sys
        sys.path.insert(0, str(ROOT / 'tools'))
        import storage_layout
        places = storage_layout.LAYOUT.places
        matter = {places[role] for role in ('matter_config', 'matter_counters', 'matter_kvs', 'matter_attributes')}
        self.assertNotIn(places['factory'], matter)
        gate = code('matter_store_gate.c')
        self.assertIn('storage_map_nvs_label(STORAGE_MATTER_KVS)', gate)
        self.assertRegex(gate, r'strcmp\(part, gated\)')
        record = code('factory_record.c')
        opens = re.findall(r'nvs_open(?:_from_partition)?\(([^;]*?),\s*FACTORY_RECORD_NAMESPACE', record)
        self.assertEqual(opens, ['storage_map_nvs_label(STORAGE_FACTORY)'] * 3)
        self.assertEqual(len(re.findall(r'\bnvs_open\w*\(', record)), 3)
        self.assertNotRegex(record, r'STORAGE_MATTER_\w+|NVS_DEFAULT_PART_NAME|nvs_open\(')
        # No other source of the factory data opens or writes NVS at all.
        for name in ('matter_factory.cpp', 'onboarding_payload.c', 'factory_entropy.c',
                     'attestation_common_data.c'):
            self.assertNotRegex(code(name), r'\bnvs_(open|set|erase|commit)\w*\(', name)


class SecrecyTest(unittest.TestCase):
    def test_nothing_of_the_record_is_logged(self):
        for name in ('factory_record.c', 'onboarding_payload.c', 'factory_entropy.c',
                     'attestation_common_data.c'):
            self.assertNotRegex(code(name), r'\b(ESP_LOG\w*|ESP_EARLY_LOG\w*|printf|puts|ChipLog\w*|esp_rom_printf)\s*\(',
                                name)
        glue = code('matter_factory.cpp')
        self.assertNotRegex(glue, r'\b(printf|puts|ChipLog\w*|esp_rom_printf|ESP_LOG_BUFFER\w*)\s*\(')
        logs = re.findall(r'ESP_LOG\w\(TAG,\s*("[^"]*")\s*(?:,\s*([^;]*))?\);', glue)
        self.assertEqual(len(logs), len(re.findall(r'ESP_LOG\w\(', glue)))
        # A constant text, or the status code of the record step: never a field of the record.
        self.assertEqual(sorted(argument for _, argument in logs), ['', '', 'static_cast<int>(status)'])
        for name in ('xiaomi_rpc.cpp', '../components/xiaomi/onboarding_rpc.h',
                     '../products/mijia.vacuum.v2/lan_rpc.cpp'):
            self.assertNotRegex(code(name), r'ESP_LOG\w*\([^;]*onboarding', name)

    def test_the_payload_has_one_way_out(self):
        shared = ROOT / 'components/xiaomi/onboarding_rpc.h'
        sources = list(MAIN.glob('*.c*')) + [shared] + list((ROOT / 'products').glob('*/*.cpp'))
        users = sorted(path.name for path in sources
                       if 'matter_factory_onboarding' in COMMENT.sub('', path.read_text()))
        self.assertEqual(users, ['matter_factory.cpp', 'onboarding_rpc.h'])
        rpc = code('xiaomi_rpc.cpp')
        reader = COMMENT.sub('', shared.read_text())
        robot = code('../products/mijia.vacuum.v2/lan_rpc.cpp')
        self.assertEqual(reader.count('matter_factory_onboarding('), 1)
        self.assertEqual((reader + rpc + robot).count('"matter.get_onboarding"'), 1)
        # Both products use the LAN-only reader. Only 3H wires in the renewal callback.
        self.assertIn('if (!lan_peer || (!renew && strcmp(method, "matter.get_onboarding")))', reader)
        self.assertEqual((reader + rpc + robot).count('"matter.reset_onboarding"'), 1)
        self.assertIn('!strcmp(method, "matter.reset_onboarding") ? reset_onboarding : nullptr', rpc)
        self.assertIn('xiaomi_rpc::onboarding(method, params, lan_peer, renew)', rpc)
        self.assertIn('xiaomi_rpc::onboarding(method, params, peer)', robot)
        # The renewal answers with no field of the record, old or new.
        reset = function(rpc, 'cJSON *reset_onboarding(')
        self.assertEqual(re.findall(r'cJSON_Add\w+ToObject\(reply, "(\w+)"', reset), ['fabrics'])
        self.assertNotRegex(reset, r'current\.(qr|discriminator)|passcode')
        self.assertRegex(code('xiaomi_cloud.cpp') + code('xiaomi_cloud_session.cpp'),
                         r'xiaomi_rpc_dispatch\([^;]*(nullptr|NULL)\)')
        for name in ('xiaomi_cloud.cpp', 'xiaomi_cloud_session.cpp', 'xiaomi_property_report.cpp', 'miio_lan.cpp',
                     'miio_wire.c', 'xiaomi_ots.c'):
            text = code(name)
            for word in ('onboarding', 'factory_record', 'passcode'):
                self.assertNotIn(word, text, name)
        # The device information has no field of it.
        info = function(rpc, 'if (!strcmp(method, "miIO.info"))')
        self.assertEqual(sorted(set(re.findall(r'cJSON_Add\w+ToObject\(info, "(\w+)"', info))),
                         ['boot', 'fw_ver', 'hw_ver', 'life', 'mac', 'model'])
        # Read from flash for each answer: no copy of the passcode is kept in static memory.
        glue = code('matter_factory.cpp')
        self.assertNotRegex(glue, r'\bstatic\s+(factory_record_t|matter_onboarding_t)\b')
        self.assertEqual(len(re.findall(r'^(?:static\s+)?(?:factory_record_t|matter_onboarding_t)\s+\w+;',
                                        code('factory_record.c') + glue, re.MULTILINE)), 0)


class InstanceTest(unittest.TestCase):
    def test_parameters_are_inside_the_specification(self):
        header = (MAIN / 'factory_record.h').read_text()
        value = lambda name: int(re.search(rf'#define {name} (\d+)', header).group(1))  # noqa: E731
        self.assertEqual(value('FACTORY_RECORD_ITERATIONS'), 1000)
        self.assertTrue(1000 <= value('FACTORY_RECORD_ITERATIONS') <= 100000)
        self.assertTrue(16 <= value('FACTORY_RECORD_SALT_BYTES') <= 32)
        self.assertEqual(value('FACTORY_RECORD_VERIFIER_BYTES'), 32 + 65)
        self.assertGreaterEqual(value('FACTORY_RECORD_UNIQUE_ID_BYTES'), 16)
        glue = code('matter_factory.cpp')
        for bound in ('kSpake2p_VerifierSerialized_Length == FACTORY_RECORD_VERIFIER_BYTES',
                      'kSpake2p_Min_PBKDF_Salt_Length', 'kSpake2p_Max_PBKDF_Salt_Length',
                      'kSpake2p_Min_PBKDF_Iterations', 'kSpake2p_Max_PBKDF_Iterations'):
            self.assertIn(bound, glue)

    def test_instance_description_is_the_images(self):
        glue = code('matter_factory.cpp')
        text = lambda name: re.search(rf'constexpr char {name}\[\] = "([^"]*)";', glue).group(1)  # noqa: E731
        self.assertEqual(text('kVendorName'), 'Xiaomi Communications Co., Ltd.')
        self.assertIn('kProductName[] = MIOT_PRODUCT_NAME;', glue)
        self.assertIn('kHardwareVersionString[] = MIOT_HARDWARE_NAME;', glue)
        profile = code('miot_product.h')
        for product, board in (('Mi Air Purifier 3H', 'MB3 prototype'),
                               ('Mi Robot Vacuum-Mop Essential', 'MJSTG1')):
            self.assertIn(f'#define MIOT_PRODUCT_NAME "{product}"', profile)
            self.assertIn(f'#define MIOT_HARDWARE_NAME "{board}"', profile)
        self.assertEqual(re.search(r'kHardwareVersion = (\d+);', glue).group(1), '1')
        # Vendor and product id are the image's own configuration, as in the common attestation.
        self.assertRegex(glue, r'factory_instance_t instance = \{CONFIG_DEVICE_VENDOR_ID,\s*CONFIG_DEVICE_PRODUCT_ID,')
        defaults = (ROOT / 'sdkconfig.defaults').read_text()
        self.assertIn('CONFIG_DEVICE_VENDOR_ID=0xFFF2\n', defaults)
        self.assertIn('CONFIG_DEVICE_PRODUCT_ID=0x8001\n', defaults)
        # The serial number is the station MAC address, not the Xiaomi device id.
        ready = function(glue, 'extern "C" bool matter_factory_ready()')
        self.assertIn('esp_read_mac(mac, ESP_MAC_WIFI_STA)', ready)
        self.assertNotIn('xiaomi_identity', glue)
        self.assertNotIn('did', re.findall(r'\b\w+\b', ready))


if __name__ == '__main__':
    unittest.main()
