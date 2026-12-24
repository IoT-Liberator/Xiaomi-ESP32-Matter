"""The partition layout: the table, its Kconfig lines, the slot size and the firmware's storage map."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import size_budget  # noqa: E402
import storage_layout  # noqa: E402

ACCESS = {'absent': 0, 'nvs': 1, 'raw': 2, 'read_only': 3}


LAYOUT = storage_layout.LAYOUT


def table(layout=LAYOUT):
    return storage_layout.parse_csv((ROOT / layout.table).read_text())


def binary(partitions):
    blob = b''.join(struct.pack('<2sBBII16sI', b'\xaa\x50', p.type, p.subtype, p.offset, p.size,
                                p.name.encode(), 0) for p in partitions)
    return blob + b'\xeb\xeb' + b'\xff' * 14 + b'\0' * 16 + b'\xff' * 64


def application_build():
    top = (ROOT / 'main/CMakeLists.txt').read_text()
    shared = (ROOT / 'main/platform_sources.cmake').read_text()
    return top.replace('include("${CMAKE_CURRENT_LIST_DIR}/platform_sources.cmake")',
                       shared.replace('${CMAKE_CURRENT_LIST_DIR}/', ''))


class StorageLayoutTest(unittest.TestCase):
    def test_stock_table_file_is_the_stock_table(self):
        stock = table()
        self.assertEqual(LAYOUT.table, 'partitions-stock.csv')
        self.assertEqual(stock, storage_layout.STOCK_TABLE)
        self.assertEqual([(p.name, p.offset, p.size) for p in stock], [
            ('nvs', 0x9000, 0x4000), ('otadata', 0xD000, 0x2000), ('phy_init', 0xF000, 0x1000),
            ('miio_fw1', 0x10000, 0x160000), ('miio_fw2', 0x170000, 0x160000), ('test', 0x2D0000, 0x13000),
            ('mimcu', 0x2E3000, 0x100000), ('coredump', 0x3E3000, 0x10000), ('minvs', 0x3F8000, 0x4000)])
        self.assertEqual(storage_layout.find(stock, 'mimcu')[1:3], (0x01, 0xFD))
        self.assertEqual(storage_layout.find(stock, 'minvs')[1:3], (0x01, 0xFE))
        self.assertEqual(storage_layout.find(stock, 'coredump')[1:3], (0x01, 0x03))

    def test_registered_range_is_the_gap_below_the_protected_partition(self):
        stock = LAYOUT
        (device,) = storage_layout.external_partitions(stock, table(stock))
        self.assertEqual(device, storage_layout.Partition('devrec', 0x01, 0x02, 0x3F3000, 0x5000))
        coredump, minvs = storage_layout.find(table(stock), 'coredump'), storage_layout.find(table(stock), 'minvs')
        self.assertEqual(device.offset, coredump.offset + coredump.size)
        self.assertEqual(device.offset + device.size, minvs.offset)
        # The range is whatever the table leaves: it cannot be made to reach into a neighbour.
        rows = list(storage_layout.STOCK_TABLE)
        lower = rows[:8] + [rows[8]._replace(offset=0x3F7000)]
        self.assertEqual(storage_layout.external_partitions(stock, lower)[0].size, 0x4000)
        touching = rows[:7] + [rows[7]._replace(size=0x15000)] + rows[8:]
        with self.assertRaisesRegex(ValueError, 'No unallocated flash'):
            storage_layout.external_partitions(stock, touching)
        between = rows[:8] + [storage_layout.Partition('extra', 0x01, 0x40, 0x3F4000, 0x1000)] + rows[8:]
        with self.assertRaisesRegex(ValueError, 'not neighbours'):
            storage_layout.external_partitions(stock, between)
        taken = rows[:2] + [rows[2]._replace(name='devrec')] + rows[3:]
        with self.assertRaisesRegex(ValueError, 'cannot be registered'):
            storage_layout.external_partitions(stock, taken)
        # A table without the neighbours has no such range.
        with self.assertRaises(ValueError):
            storage_layout.external_partitions(stock, rows[:7])
        # A range that is not the gap of its neighbours is caught as an overlap.
        wrong = stock._replace(external=(storage_layout.External('devrec', 0x01, 0x02, 'mimcu', 'coredump'),))
        with self.assertRaisesRegex(ValueError, 'No unallocated flash'):
            storage_layout.external_partitions(wrong, table(stock))
        protected = stock._replace(external=(storage_layout.External('minvs2', 0x01, 0x02, 'coredump', 'minvs'),),
                                   never_written=('minvs', 'minvs2'))
        with self.assertRaisesRegex(ValueError, 'overlaps'):
            storage_layout.external_partitions(protected, table(stock))

    def test_stock_table_has_no_entry_for_the_registered_range(self):
        # The table on the unit is never rewritten: the range must stay outside it.
        text = (ROOT / 'partitions-stock.csv').read_text()
        rows = [line for line in text.splitlines() if line and not line.startswith('#')]
        self.assertEqual(len(rows), 9)
        self.assertNotIn('devrec', ''.join(rows))
        self.assertNotIn('devrec', [p.name for p in storage_layout.STOCK_TABLE])

    def test_slot_size_matches_the_budget(self):
        self.assertEqual(storage_layout.app_slot_bytes(table()), size_budget.STOCK_SLOT_BYTES)
        uneven = list(storage_layout.STOCK_TABLE)
        uneven[4] = uneven[4]._replace(size=0x150000)
        with self.assertRaises(ValueError):
            storage_layout.app_slot_bytes(uneven)

    def test_every_role_has_its_partition_and_nothing_points_at_a_protected_one(self):
        stock = LAYOUT
        storage_layout.check_places(stock, table())
        self.assertEqual(set(stock.places), set(storage_layout.ROLES))
        self.assertEqual(stock.never_written, ('minvs',))
        broken = stock._replace(kconfig={**stock.kconfig, 'CONFIG_CHIP_KVS_NAMESPACE_PARTITION_LABEL': '"minvs"'})
        with self.assertRaisesRegex(ValueError, 'never be written'):
            storage_layout.check_places(broken, table(stock))
        with self.assertRaises(ValueError):
            storage_layout.check_places(stock, storage_layout.STOCK_TABLE[:6])

    def test_requested_configuration_is_what_the_layout_needs(self):
        # sdkconfig.defaults asks for every line the layout needs; an option that must be off is
        # not mentioned there.
        requested = storage_layout.fragment_values((ROOT / 'sdkconfig.defaults').read_text())
        for option, value in LAYOUT.kconfig.items():
            self.assertEqual(requested.get(option, 'n'), value, option)
        text = ''.join(f'{option}={value}\n' for option, value in requested.items())
        self.assertEqual(storage_layout.config_problems(LAYOUT, text), [])
        for name in ('STORAGE_LAYOUT', 'BOOT_HEALTH_APPLICATION', 'fctry', '"nvs"'):
            self.assertNotIn(name, text)

    def test_a_configuration_that_differs_is_reported(self):
        stock = LAYOUT
        text = ''.join(f'{option}={value}\n' for option, value in stock.kconfig.items())
        self.assertEqual(storage_layout.config_problems(stock, text), [])
        for option, value in stock.kconfig.items():
            other = text.replace(f'{option}={value}\n', f'{option}={"y" if value == "n" else "0x7000" if value == "0x8000" else "n"}\n')
            self.assertEqual(len(storage_layout.config_problems(stock, other)), 1, option)
            if value != 'n':
                removed = text.replace(f'{option}={value}\n', '')
                self.assertEqual(len(storage_layout.config_problems(stock, removed)), 1, option)
        # The SDK's default label, a label that must never be written, a core dump to flash.
        self.assertTrue(storage_layout.config_problems(
            stock, text.replace('CONFIG_ESP_MATTER_NVS_PART_NAME="coredump"', 'CONFIG_ESP_MATTER_NVS_PART_NAME="nvs"')))
        self.assertTrue(storage_layout.config_problems(stock, text + 'CONFIG_SOME_OTHER_LABEL="minvs"\n'))
        self.assertTrue(storage_layout.config_problems(stock, text + 'CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH=y\n'))
        self.assertEqual(storage_layout.config_problems(
            stock, text.replace('CONFIG_PARTITION_TABLE_OFFSET=0x8000', 'CONFIG_PARTITION_TABLE_OFFSET=32768')), [])

    def test_the_application_confirms_a_new_image(self):
        health = set(storage_layout.APPLICATION_HEALTH_SYMBOLS)
        everything = health | set(storage_layout.EXTERNAL_SYMBOLS)
        check = storage_layout.boot_confirmation_problems
        # The application's check and the registration of the device records: all of it linked.
        self.assertEqual(check(everything), [])
        self.assertEqual(len(check(set())), len(everything))
        for name in everything:
            self.assertEqual(len(check(everything - {name})), 1, name)
        # The names are the firmware's.
        core = (ROOT / 'main/boot_health_core.c').read_text()
        for name in health:
            self.assertRegex(core, r'\n(?:void|bool|boot_health_wait_t) ' + name + r'\(')
        self.assertIn('esp_partition_register_external(', (ROOT / 'main/storage_map.c').read_text())
        # Nothing selects the check: it is compiled into every image.
        cmake = application_build()
        self.assertIn('list(APPEND APP_SRCS "boot_health.c")', cmake)
        self.assertEqual(cmake.count('"boot_health_core.c"'), 1)
        self.assertLess(cmake.index('"boot_health_core.c"'), cmake.index('if(CONFIG_MCU_MIIO_EXT)'))
        self.assertFalse((ROOT / 'main/Kconfig.projbuild').exists())

    def test_factory_data_is_the_units_own_record_and_the_common_chain(self):
        everything = set(storage_layout.ATTESTATION_SYMBOLS + storage_layout.RECORD_SYMBOLS)
        check = storage_layout.factory_data_problems
        common = 'CONFIG_CUSTOM_DAC_PROVIDER=y\n'
        key = bytes(range(1, 33))
        with_key, without_key = b'image' + key + b'image', b'image' * 20
        # The common chain and the generator, all of it, by symbol and by the bytes of the key.
        self.assertEqual(check(common, everything, with_key, key), [])
        self.assertEqual(check(common, everything), [])
        self.assertEqual(len(check('', everything, with_key, key)), 1)
        self.assertEqual(len(check(common, everything, without_key, key)), 1)
        for name in everything:
            self.assertEqual(len(check(common, everything - {name}, with_key, key)), 1, name)
        # No attestation from a provisioned partition, the SDK's example or a secure certificate.
        self.assertEqual(len(storage_layout.OTHER_ATTESTATION_PROVIDERS), 3)
        for option in storage_layout.OTHER_ATTESTATION_PROVIDERS:
            self.assertEqual(len(check(common + option + '=y\n', everything, with_key, key)), 1, option)
            self.assertEqual(check(common + f'# {option} is not set\n', everything, with_key, key), [])
        # A key that is not known cannot be looked for: that is a failure, not a pass.
        self.assertTrue(check(common, everything, with_key, None))
        self.assertTrue(check(common, everything, with_key, b'short'))
        # The names are the firmware's, each referenced from another source file than its own.
        sources = {path.name: path.read_text() for path in (ROOT / 'main').glob('*') if path.suffix in ('.c', '.cpp')}
        home = {'attestation_common_': 'attestation_common_data.c', 'factory_record_start': 'factory_record.c',
                'factory_record_read': 'factory_record.c', 'factory_record_compute_verifier': 'matter_factory.cpp',
                'factory_entropy_': 'factory_entropy.c', 'onboarding_': 'onboarding_payload.c'}
        for name in everything - {'bootloader_random_enable', 'bootloader_random_disable'}:
            defined = next(file for prefix, file in home.items() if name.startswith(prefix))
            self.assertIn(name, sources[defined], name)
            self.assertTrue(any(name + '(' in text or name + ',' in text
                                for file, text in sources.items() if file != defined), name)
        self.assertIn('bootloader_random_enable();', sources['factory_entropy.c'])
        self.assertIn('bootloader_random_disable();', sources['factory_entropy.c'])
        # Each source is compiled once, into every image.
        cmake = application_build()
        for file in ('matter_factory.cpp', 'factory_record.c', 'factory_entropy.c', 'onboarding_payload.c',
                     'attestation_common_data.c'):
            self.assertEqual(cmake.count(f'"{file}"'), 1, file)
        # The chain, the record and the generator stay in their own sources.
        own = ('attestation_common', 'factory_record', 'factory_entropy', 'set_custom_dac_provider',
               'bootloader_random')
        for file, text in sources.items():
            if file in ('matter_factory.cpp', 'factory_record.c', 'factory_entropy.c',
                        'attestation_common_data.c'):
                continue
            for word in own:
                self.assertNotIn(word, text, f'{file} uses {word}')
        defaults = (ROOT / 'sdkconfig.defaults').read_text()
        self.assertIn('CONFIG_CUSTOM_DAC_PROVIDER=y\n', defaults)
        self.assertNotIn('FACTORY_PARTITION_DAC_PROVIDER', defaults)

    def test_the_mcu_image_store_fits_its_partition(self):
        layout = storage_layout.LAYOUT
        table = storage_layout.parse_csv((ROOT / layout.table).read_text())
        header = (ROOT / storage_layout.MCU_STORE_HEADER).read_text()
        self.assertEqual(storage_layout.mcu_store_problems(layout, table, header), [])
        slots = storage_layout.mcu_store_slots(header)
        self.assertEqual(slots, {'app': (0x1000, 0x34000), 'stock': (0x36000, 0x34000), 'eeprom': (0x6B000, 0x2000),
                                 'end': (0x6E000, 0)})
        mimcu = storage_layout.find(table, 'mimcu')
        self.assertEqual((mimcu.offset, mimcu.size, mimcu.subtype), (0x2E3000, 0x100000, 0xFD))
        self.assertLessEqual(slots['end'][0], mimcu.size)
        # The partition the store writes ends where Matter's storage starts, far below `minvs`.
        self.assertEqual(mimcu.offset + mimcu.size, storage_layout.find(table, 'coredump').offset)
        mutants = (
            header.replace('#define STM32_UPDATE_3H_STOCK_OFFSET 0x36000u', '#define STM32_UPDATE_3H_STOCK_OFFSET 0x35000u'),
            header.replace('#define STM32_UPDATE_3H_EEPROM_OFFSET 0x6B000u', '#define STM32_UPDATE_3H_EEPROM_OFFSET 0x6B800u'),
            header.replace('#define STM32_UPDATE_3H_STORE_END 0x6E000u', '#define STM32_UPDATE_3H_STORE_END 0x6D000u'),
            header.replace('#define STM32_UPDATE_3H_IMAGE_MAX 0x34000u', '#define STM32_UPDATE_3H_IMAGE_MAX 0x40000u'),
            header.replace('#define STM32_UPDATE_APP_OFFSET 0x1000u', '#define STM32_UPDATE_APP_OFFSET 0x0u'),
            header.replace('#define STM32_UPDATE_EEPROM_BYTES', '#define STM32_UPDATE_EEPROM_SIZE'),
        )
        for number, mutant in enumerate(mutants):
            self.assertNotEqual(mutant, header, number)
            self.assertTrue(storage_layout.mcu_store_problems(layout, table, mutant), number)
        # A partition too small for the store, a protected one, and one that another role uses.
        small = tuple(p._replace(size=0x6D000) if p.name == 'mimcu' else p for p in table)
        self.assertTrue(storage_layout.mcu_store_problems(layout, small, header))
        for label in ('minvs', 'coredump', 'devrec', 'nowhere'):
            moved = layout._replace(places={**layout.places, 'mcu_images': label})
            self.assertTrue(storage_layout.mcu_store_problems(moved, table, header), label)

    def test_binary_table_round_trip_and_rejections(self):
        self.assertEqual(storage_layout.parse_binary(binary(table())), table())
        stock = storage_layout.STOCK_TABLE
        flagged = bytearray(binary(stock))
        flagged[28] = 1
        overlapping = stock[:7] + (stock[7]._replace(offset=0x3E2000),) + stock[8:]
        beyond = stock[:8] + (stock[8]._replace(size=0x9000),)
        for blob in (b'', b'\xff' * 64, bytes(flagged), binary(overlapping), binary(beyond), binary(stock + stock[:1])):
            with self.assertRaises(ValueError):
                storage_layout.parse_binary(blob)
        for text in ('nvs, data, nvs, 0x9000\n', 'nvs, data, nvs, 0x9000, 0x4000, encrypted\n',
                     'nvs, data, nvs, 0x8000, 0x4000\n', 'nvs, data, nvs, 0x9000, 0x4100\n', '# nothing\n'):
            with self.assertRaises(ValueError):
                storage_layout.parse_csv(text)

    def test_one_map_and_no_layout_choice(self):
        lines = [line for line in application_build().splitlines()
                 if not line.strip().startswith('#')]
        body = '\n'.join(lines)
        self.assertEqual(body.count('storage_map'), 1)
        self.assertLess(body.index('"storage_map.c"'), body.index('idf_component_register'))
        self.assertEqual(sorted(path.name for path in (ROOT / 'main').glob('storage_map*')),
                         ['storage_map.c', 'storage_map.h'])
        # One table, and nothing in the build that could select another.
        self.assertEqual(sorted(path.name for path in ROOT.glob('partitions*.csv')), ['partitions-stock.csv'])
        self.assertEqual(sorted(path.name for path in ROOT.glob('sdkconfig.*')), ['sdkconfig.defaults'])
        script = (ROOT / 'tools/build-firmware.sh').read_text()
        for word in ('STORAGE_LAYOUT', 'layout', 'CONFIG_STORAGE_LAYOUT', 'if(CONFIG_BOOT_HEALTH'):
            self.assertNotIn(word, script + body, word)

    def test_firmware_map_agrees_with_the_layout(self):
        compiler = os.environ.get('CC', 'cc')
        layout = LAYOUT
        with tempfile.TemporaryDirectory() as temporary:
            program = Path(temporary) / 'map'
            subprocess.run([compiler, '-std=c11', '-Wall', '-Wextra', '-Werror', '-I', str(ROOT / 'main'),
                            '-I', str(ROOT / 'tests/support/storage_map'), str(ROOT / 'tests/storage_map_test.c'),
                            str(ROOT / 'main/storage_map.c'), str(ROOT / 'main/matter_storage_guard.c'),
                            str(ROOT / 'main/matter_store_rule.c'),
                            '-o', str(program)], check=True)
            dumped = json.loads(subprocess.run([str(program), '--dump'], check=True, capture_output=True,
                                               text=True).stdout)
        self.assertEqual(list(dumped['places']), list(storage_layout.ROLES))
        (external,) = storage_layout.external_partitions(layout, table())
        partitions = table() + (external,)
        self.assertEqual(dumped['registered'], {
            'label': external.name, 'type': external.type, 'subtype': external.subtype,
            'offset': external.offset, 'size': external.size})
        for role, place in dumped['places'].items():
            label = layout.places[role]
            self.assertEqual(place['label'], label, role)
            partition = storage_layout.find(partitions, label)
            self.assertEqual((place['type'], place['subtype']), (partition.type, partition.subtype), role)
            if label in layout.never_written:
                self.assertEqual(place['access'], ACCESS['read_only'])
                self.assertIsNone(place['nvs_label'])
            elif role == 'mcu_images':
                self.assertEqual(place['access'], ACCESS['raw'])
                self.assertIsNone(place['nvs_label'])
            else:
                self.assertEqual(place['access'], ACCESS['nvs'])
                self.assertEqual(place['nvs_label'], label)
            if role in storage_layout.ROLE_OPTIONS:
                self.assertEqual(layout.kconfig[storage_layout.ROLE_OPTIONS[role]], f'"{label}"')

    def test_storage_gate_is_in_front_of_the_whole_nvs_interface(self):
        # main/CMakeLists.txt redirects exactly the calls the gate implements, and the gate
        # implements a wrapper for each: one that is missing would be a way around it.
        cmake = application_build()
        self.assertEqual(sorted(storage_layout.gate_wrapped_symbols(cmake)), sorted(storage_layout.GATE_WRAPPED))
        gate = (ROOT / 'main/matter_store_gate.c').read_text()
        for symbol in storage_layout.GATE_WRAPPED:
            name = symbol[len('nvs_set_'):] if symbol.startswith('nvs_set_') else None
            defined = f'__wrap_{symbol}(' in gate or (name and f'INTEGER_SETTER({name}, ' in gate)
            self.assertTrue(defined, symbol)
        # Every function of the pinned nvs.h that stores a value is in the list (nvs_set_*).
        self.assertEqual(sorted(name for name in storage_layout.GATE_WRAPPED if name.startswith('nvs_set_')),
                         sorted(f'nvs_set_{kind}' for kind in ('i8', 'u8', 'i16', 'u16', 'i32', 'u32', 'i64', 'u64',
                                                                'str', 'blob')))
        for missing in ('nvs_set_blob', 'nvs_close', 'nvs_set_u64'):
            with self.assertRaises(ValueError):
                storage_layout.gate_wrapped_symbols(cmake.replace(f' {missing}', '', 1).replace(f'{missing} ', '', 1)
                                                    if missing != 'nvs_set_blob' else cmake.replace(' nvs_set_blob)', ')'))
        with self.assertRaises(ValueError):
            storage_layout.gate_wrapped_symbols(cmake.replace('--wrap=', '--defsym='))

    def test_storage_gate_must_be_linked_before_every_call_in_the_image(self):
        every = set(storage_layout.GATE_WRAPPED) | {'__wrap_' + name for name in storage_layout.GATE_WRAPPED}
        self.assertEqual(storage_layout.gate_link_problems(every), [])
        # A call the image does not contain needs no wrapper; one it contains does.
        unused = every - {'nvs_set_i16', '__wrap_nvs_set_i16'}
        self.assertEqual(storage_layout.gate_link_problems(unused), [])
        self.assertEqual(storage_layout.gate_link_problems(every - {'__wrap_nvs_set_i16'}), ['nvs_set_i16'])
        self.assertEqual(storage_layout.gate_link_problems(every - {'__wrap_nvs_open'}), ['nvs_open'])
        # An image without the gate at all, even one that lists no NVS call.
        self.assertEqual(storage_layout.gate_link_problems(set(storage_layout.GATE_WRAPPED)), sorted(storage_layout.GATE_WRAPPED))
        self.assertEqual(storage_layout.gate_link_problems(set()), sorted(storage_layout.GATE_ALWAYS_LINKED))

    def test_storage_gate_configuration(self):
        good = ''.join(f'{option}={value}\n' for option, value in storage_layout.GATE_KCONFIG.items())
        self.assertEqual(storage_layout.gate_config_problems(good), [])
        for option in storage_layout.GATE_KCONFIG:
            changed = good.replace(f'{option}={storage_layout.GATE_KCONFIG[option]}', f'{option}=9')
            self.assertEqual(len(storage_layout.gate_config_problems(changed)), 1, option)
            removed = ''.join(line + '\n' for line in good.splitlines() if not line.startswith(option + '='))
            self.assertEqual(len(storage_layout.gate_config_problems(removed)), 1, option)
        for option in storage_layout.GATE_KCONFIG_OFF:
            self.assertEqual(len(storage_layout.gate_config_problems(good + f'{option}=y\n')), 1, option)
            self.assertEqual(storage_layout.gate_config_problems(good + f'# {option} is not set\n'), [])
        # The image built with the MIIO extensions: its own endpoint limit, the rest the same.
        ext = ''.join(f'{option}={value}\n' for option, value in storage_layout.GATE_KCONFIG_EXT.items())
        self.assertEqual(storage_layout.gate_config_problems(ext + 'CONFIG_MCU_MIIO_EXT=y\n'), [])
        self.assertEqual(len(storage_layout.gate_config_problems(ext)), 1)
        self.assertEqual(len(storage_layout.gate_config_problems(good + 'CONFIG_MCU_MIIO_EXT=y\n')), 1)
        # The repository asks for the fabric limit the reserve was computed for.
        self.assertIn('CONFIG_MAX_FABRICS=8\n', (ROOT / 'sdkconfig.defaults').read_text())
        # The limits that are not Kconfig options stop the compiler.
        lifecycle = (ROOT / 'main/matter_lifecycle.cpp').read_text()
        for limit in ('CHIP_CONFIG_MAX_FABRICS', 'CHIP_IM_MAX_NUM_SUBSCRIPTIONS', 'CHIP_CONFIG_ENABLE_ACL_EXTENSIONS',
                      'CHIP_CONFIG_EXAMPLE_ACCESS_CONTROL_MAX_ENTRIES_PER_FABRIC',
                      'CHIP_CONFIG_EXAMPLE_ACCESS_CONTROL_MAX_SUBJECTS_PER_ENTRY',
                      'CHIP_CONFIG_EXAMPLE_ACCESS_CONTROL_MAX_TARGETS_PER_ENTRY',
                      'CHIP_CONFIG_CASE_SESSION_RESUME_CACHE_SIZE', 'kMaxCHIPCertLength'):
            self.assertIn(limit, lifecycle)
        self.assertGreaterEqual(lifecycle.count('static_assert('), 7)


if __name__ == '__main__':
    unittest.main()
