"""Partition access stays inside the storage map; a never-written partition stays unwritten."""
import importlib.util
from pathlib import Path
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / 'tools/check-storage-access.py'
spec = importlib.util.spec_from_file_location('check_storage_access', TOOL)
check = importlib.util.module_from_spec(spec)
spec.loader.exec_module(check)

LABELS = check.partition_labels()
PROTECTED = check.never_written()
RANGE = check.registered_range()
MAP_SOURCE = (ROOT / 'main/storage_map.c').read_text()


def problems(text, is_map=False, relative=None):
    return [problem for _, problem in check.findings(text, is_map, LABELS, PROTECTED, relative, RANGE)]


def map_problems(text):
    return problems(text, is_map=True, relative=check.STORAGE_MAP)


class StorageAccessTest(unittest.TestCase):
    def test_labels_and_protected_partitions_come_from_the_layout(self):
        self.assertEqual(PROTECTED, {'minvs'})
        self.assertEqual({'nvs', 'otadata', 'phy_init', 'miio_fw1', 'miio_fw2', 'mimcu', 'coredump', 'minvs', 'devrec'}, LABELS)
        self.assertEqual(RANGE, (0x3F3000, 0x5000))
        self.assertNotIn('test', LABELS)

    def test_flash_writes_and_erases_are_rejected_everywhere(self):
        for call in ('esp_partition_write(p, 0, data, 4);', 'esp_partition_erase_range(p, 0, 4096);',
                     'esp_partition_write_raw(p, 0, data, 4);', 'nvs_flash_erase();',
                     'nvs_flash_erase_partition(label);', 'nvs_flash_erase_partition_ptr(p);',
                     'esp_flash_write(NULL, data, 0x3f8000, 4);', 'esp_flash_erase_region(NULL, 0x3f8000, 4096);',
                     'spi_flash_erase_range (0x3f8000, 4096);', 'esp_partition_copy(a, 0, b, 0, 4096);',
                     'x("http://a"); nvs_flash_erase();', 'log("/* not a comment"); nvs_flash_erase(); /* end */',
                     'wl_mount(p, &h);', 'esp_vfs_spiffs_register(&conf);', 'esp_partition_register_external(NULL, 0x3f3000, 0x5000, "x", 1, 2, &p);'):
            for is_map in (False, True):
                self.assertEqual(len(problems(call, is_map)), 1, call)
            # Every source but the map and the boot health check has no exception at all.
            self.assertEqual(len(problems(call, True, 'main/storage_map.h')), 1, call)
            self.assertEqual(len(problems(call, False, 'main/app_main.c')), 1, call)

    def test_the_map_may_register_and_erase_the_unallocated_range_only(self):
        self.assertEqual(map_problems(MAP_SOURCE), [])
        self.assertEqual((check.constant(MAP_SOURCE, 'DEVICE_OFFSET'), check.constant(MAP_SOURCE, 'DEVICE_BYTES')), RANGE)
        # The same text is not allowed anywhere else.
        self.assertTrue(problems(MAP_SOURCE, True, 'main/storage_map.h'))
        self.assertTrue(problems(MAP_SOURCE, False, 'main/app_main.c'))
        register = 'NULL, DEVICE_OFFSET, DEVICE_BYTES, device.label,'
        erase = 'esp_partition_erase_range(device_partition, 0, DEVICE_BYTES)'
        self.assertIn(register, MAP_SOURCE)
        self.assertIn(erase, MAP_SOURCE)
        mutants = (
            # Another offset, another size, another chip, a range that reaches into `minvs`.
            MAP_SOURCE.replace(register, 'NULL, MINVS_OFFSET, DEVICE_BYTES, device.label,'),
            MAP_SOURCE.replace(register, 'NULL, DEVICE_OFFSET, DEVICE_BYTES + SECTOR_BYTES, device.label,'),
            MAP_SOURCE.replace(register, 'NULL, DEVICE_OFFSET, 0x9000, device.label,'),
            MAP_SOURCE.replace(register, 'chip, DEVICE_OFFSET, DEVICE_BYTES, device.label,'),
            MAP_SOURCE.replace('#define MINVS_OFFSET 0x3F8000', '#define MINVS_OFFSET 0x3F9000')
                     .replace('_Static_assert', '//'),
            MAP_SOURCE.replace('#define DEVICE_BYTES (MINVS_OFFSET - DEVICE_OFFSET)', '#define DEVICE_BYTES 0x9000'),
            MAP_SOURCE.replace('#define COREDUMP_BYTES 0x10000', '#define COREDUMP_BYTES 0xF000'),
            MAP_SOURCE.replace('#define DEVICE_OFFSET (COREDUMP_OFFSET + COREDUMP_BYTES)',
                              '#define DEVICE_OFFSET offset_of_the_range()'),
            MAP_SOURCE + '\n#undef DEVICE_BYTES\n#define DEVICE_BYTES 0x9000\n',
            # The protected partition's entry, or a label of the table, registered instead.
            MAP_SOURCE.replace(register, 'NULL, DEVICE_OFFSET, DEVICE_BYTES, stock_records.label,'),
            MAP_SOURCE.replace(register, 'NULL, DEVICE_OFFSET, DEVICE_BYTES, "minvs",'),
            # Erasing something else: another partition, another length, another offset, twice.
            MAP_SOURCE.replace(erase, 'esp_partition_erase_range(below, 0, DEVICE_BYTES)'),
            MAP_SOURCE.replace(erase, 'esp_partition_erase_range(device_partition, 0, 2 * DEVICE_BYTES)'),
            MAP_SOURCE.replace(erase, 'esp_partition_erase_range(device_partition, DEVICE_BYTES, DEVICE_BYTES)'),
            MAP_SOURCE.replace(erase, erase + ' + ' + erase),
            MAP_SOURCE.replace(erase, 'nvs_flash_erase_partition_ptr(device_partition)'),
            MAP_SOURCE.replace(erase, 'esp_partition_write(device_partition, 0, block, sizeof(block))'),
            # The pointer taken from anywhere but the registration.
            MAP_SOURCE.replace('  error = prepare_first_use();',
                              '  device_partition = esp_partition_find_first(1, 0xFE, NULL);\n  error = prepare_first_use();'),
            MAP_SOURCE.replace('  error = prepare_first_use();',
                              '  lookup(&device_partition);\n  error = prepare_first_use();'),
            MAP_SOURCE.replace('  error = prepare_first_use();', '  device_partition++;\n  error = prepare_first_use();'),
            MAP_SOURCE.replace('static const esp_partition_t *device_partition;',
                              'static const esp_partition_t *device_partition;\n'
                              'static const esp_partition_t **alias(void) { extern const esp_partition_t *device_partition; '
                              'return (void *)device_partition; }'),
        )
        for number, mutant in enumerate(mutants):
            self.assertNotEqual(mutant, MAP_SOURCE, number)
            self.assertTrue(map_problems(mutant), number)

    def test_the_map_may_write_and_erase_the_mcu_image_partition_only(self):
        lookup = 'mcu_images.label);'
        write = 'esp_partition_write(mcu_partition, offset, data, size)'
        erase = 'esp_partition_erase_range(mcu_partition, offset, size)'
        for text in (lookup, write, erase):
            self.assertEqual(MAP_SOURCE.count(text), 1, text)
        mutants = (
            # Another partition, another range, a second write or erase.
            MAP_SOURCE.replace(write, 'esp_partition_write(device_partition, offset, data, size)'),
            MAP_SOURCE.replace(write, 'esp_partition_write(mcu_partition, offset + MIMCU_BYTES, data, size)'),
            MAP_SOURCE.replace(write, write + ' + ' + write),
            MAP_SOURCE.replace(erase, 'esp_partition_erase_range(mcu_partition, 0, MIMCU_BYTES)'),
            MAP_SOURCE.replace(erase, erase + ' + ' + erase),
            MAP_SOURCE.replace(write, 'esp_partition_write_raw(mcu_partition, offset, data, size)'),
            # The partition taken from anywhere but the lookup of its own table entry.
            MAP_SOURCE.replace(lookup, 'stock_records.label);'),
            MAP_SOURCE.replace(lookup, '"minvs");'),
            MAP_SOURCE.replace('  return mcu_partition ? esp_partition_write(',
                              '  mcu_partition = other_partition();\n  return mcu_partition ? esp_partition_write('),
            MAP_SOURCE.replace('  return mcu_partition ? esp_partition_write(',
                              '  mcu_partition++;\n  return mcu_partition ? esp_partition_write('),
            MAP_SOURCE.replace('  return mcu_partition ? esp_partition_write(',
                              '  lookup(&mcu_partition);\n  return mcu_partition ? esp_partition_write('),
            MAP_SOURCE.replace('= mcu_images_at(offset, size, &error);\n  return mcu_partition ? esp_partition_write(',
                              '= esp_partition_find_first(1, 0xFE, NULL);\n  return mcu_partition ? esp_partition_write('),
        )
        for number, mutant in enumerate(mutants):
            self.assertNotEqual(mutant, MAP_SOURCE, number)
            self.assertTrue(map_problems(mutant), number)
        # The raw calls of the map belong to the MCU image store and to no other source.
        for call in ('storage_map_mcu_images_write(0, data, 4);', 'storage_map_mcu_images_erase(0, 4096);',
                     'storage_map_mcu_images_read(0, data, 4);'):
            self.assertEqual(problems(call, False, check.MCU_STORE), [], call)
            self.assertEqual(len(problems(call, False, 'main/app_main.c')), 1, call)
            self.assertEqual(len(problems(call, False, 'main/stm32_update_job.cpp')), 1, call)
        # The store itself has no way to flash but those calls.
        self.assertEqual(len(problems('esp_partition_write(p, 0, data, 4);', False, check.MCU_STORE)), 1)
        self.assertEqual(len(problems('esp_partition_find_first(1, 0xFD, "x");', False, check.MCU_STORE)), 1)

    def test_boot_health_may_rewrite_one_otadata_sector_only(self):
        source = (ROOT / check.BOOT_HEALTH).read_text()
        clean = lambda text: problems(text, False, check.BOOT_HEALTH)  # noqa: E731
        self.assertEqual(clean(source), [])
        # The same calls anywhere else are rejected: three writes or lookups.
        self.assertGreaterEqual(len(problems(source, False, 'main/app_main.c')), 3)
        lookup = 'esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, NULL);'
        erase = 'esp_partition_erase_range(otadata, plan.sector * otadata->erase_size, otadata->erase_size)'
        write = 'esp_partition_write(otadata, plan.sector * otadata->erase_size, plan.entry,'
        for text in (lookup, erase, write):
            self.assertIn(text, source)
        mutants = (
            # Another partition looked up, or the looked-up one replaced.
            source.replace(lookup, 'esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0xFE, NULL);'),
            source.replace(lookup, 'esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, "nvs");'),
            source.replace(lookup, lookup + '\n  otadata = target;'),
            source.replace(lookup, lookup + '\n  retarget(&otadata);'),
            source.replace(lookup, 'previous_slot();'),
            # Erasing or writing something else: an application slot, the whole partition,
            # another offset, other data, a second write.
            source.replace(erase, 'esp_partition_erase_range(target, plan.sector * otadata->erase_size, otadata->erase_size)'),
            source.replace(erase, 'esp_partition_erase_range(otadata, 0, otadata->size)'),
            source.replace(erase, 'esp_partition_erase_range(otadata, 0, 2 * otadata->erase_size)'),
            source.replace(write, 'esp_partition_write(target, plan.sector * otadata->erase_size, plan.entry,'),
            source.replace(write, 'esp_partition_write(otadata, 0, plan.entry,'),
            source.replace(write, 'esp_partition_write(otadata, plan.sector * otadata->erase_size, first,'),
            source.replace('  if (!read_entries(otadata, first, second) ||',
                           '  esp_partition_write(otadata, plan.sector * otadata->erase_size, plan.entry,\n'
                           '                      sizeof(plan.entry));\n  if (!read_entries(otadata, first, second) ||'),
            source + '\nstatic void wipe(const esp_partition_t *p) { nvs_flash_erase_partition_ptr(p); }\n',
            source + '\nstatic void wipe(const esp_partition_t *p) { esp_partition_erase_range(p, 0, p->size); }\n',
        )
        for number, mutant in enumerate(mutants):
            self.assertNotEqual(mutant, source, number)
            self.assertTrue(clean(mutant), number)

    def test_constants_are_evaluated_like_the_compiler(self):
        code = '#define A 0x10\n#define B (A + 2 * A)\n#define C (B - A) / 4\n#define D f(1)\n#define E E\n#define F 16u\n'
        self.assertEqual([check.constant(code, name) for name in 'ABCF'], [16, 48, 8, 16])
        for name in ('D', 'E', 'G'):
            with self.assertRaises(ValueError):
                check.constant(code, name)

    def test_lookups_and_initialisation_belong_to_the_maps(self):
        for call in ('esp_partition_find_first(1, 0x03, NULL);', 'esp_partition_find(1, 0xff, NULL);',
                     'nvs_flash_init();', 'nvs_flash_init_partition(label);', 'nvs_flash_init_partition_ptr(p);',
                     'nvs_flash_deinit_partition(label);', 'use(storage_map_place(STORAGE_STOCK_RECORDS)->label);'):
            self.assertEqual(len(problems(call)), 1, call)
            self.assertEqual(problems(call, is_map=True), [], call)

    def test_partition_labels_are_rejected_outside_the_maps(self):
        for label in ('nvs', 'devrec', 'coredump', 'mimcu', 'minvs'):
            self.assertEqual(len(problems(f'const char *where = "{label}";')), 1, label)
        self.assertEqual(problems('// the "nvs" partition\n/* or "minvs" */ ESP_LOGE("nvs_user", "minvs is read-only");'), [])

    def test_nvs_calls_must_take_the_label_from_the_map(self):
        good = ('nvs_open_from_partition(storage_map_nvs_label(STORAGE_XIAOMI), "xiaomi", NVS_READONLY, &h);',
                'nvs_get_stats( storage_map_nvs_label(STORAGE_WIFI_JOURNAL), &stats);',
                'nvs_open("purifier", NVS_READWRITE, &h);', 'nvs_entry_find_in_handle(h, NVS_TYPE_ANY, &it);')
        bad = ('nvs_open_from_partition(label, "xiaomi", NVS_READWRITE, &h);',
               'nvs_open_from_partition(kPartition, kNamespace, mode, &value);',
               'nvs_get_stats(NULL, &stats);', 'nvs_entry_find(part, ns, NVS_TYPE_ANY, &it);')
        for call in good:
            self.assertEqual(problems(call), [], call)
        for call in bad:
            self.assertEqual(len(problems(call)), 1, call)

    def test_the_protected_partition_is_a_read_only_table_entry_only(self):
        self.assertEqual(map_problems(MAP_SOURCE), [])
        self.assertIn('"minvs"', MAP_SOURCE)
        mutants = (
            MAP_SOURCE.replace('STORAGE_READ_ONLY}', 'STORAGE_NVS}'),
            MAP_SOURCE.replace('STORAGE_READ_ONLY}', 'STORAGE_RAW}'),
            MAP_SOURCE.replace('return nvs_flash_init_partition_ptr(partition);',
                              'return nvs_flash_init_partition(stock_records.label);'),
            MAP_SOURCE.replace('return nvs_flash_init_partition_ptr(device_partition);',
                              'return nvs_flash_init_partition(stock_records.label);'),
            MAP_SOURCE.replace('matter.label);', 'stock_records.label);'),
            MAP_SOURCE.replace('return &matter;', 'return &stock_records;\n  case STORAGE_ROLE_COUNT:\n'
                              '    return nvs_flash_init_partition("minvs") ? &absent : &matter;'),
            MAP_SOURCE + '\nstatic void format(void) { use(&stock_records); }\n',
            MAP_SOURCE.replace('(esp_partition_subtype_t)matter.subtype, matter.label);',
                              '(esp_partition_subtype_t)SUBTYPE_MINVS, NULL);'),
            MAP_SOURCE.replace('(esp_partition_subtype_t)matter.subtype, matter.label);',
                              '(esp_partition_subtype_t)0xFE, NULL);'),
        )
        for number, mutant in enumerate(mutants):
            self.assertNotEqual(mutant, MAP_SOURCE, number)
            self.assertTrue(map_problems(mutant), number)

    def test_the_protected_partition_is_read_and_never_written(self):
        read = 'esp_partition_read(stock_partition, offset, data, size)'
        self.assertEqual(MAP_SOURCE.count(read), 1)
        mutants = (
            MAP_SOURCE.replace(read, 'esp_partition_write(stock_partition, offset, data, size)'),
            MAP_SOURCE.replace(read, 'esp_partition_erase_range(stock_partition, offset, size)'),
            MAP_SOURCE.replace(read, 'esp_partition_write_raw(stock_partition, offset, data, size)'),
            MAP_SOURCE.replace(read, 'nvs_flash_init_partition_ptr(stock_partition)'
                                     ' + nvs_flash_erase_partition_ptr(stock_partition)'),
        )
        for number, mutant in enumerate(mutants):
            self.assertNotEqual(mutant, MAP_SOURCE, number)
            self.assertTrue(map_problems(mutant), number)
        # The one write clears the flag of one record: no other byte, value or length.
        write = 'esp_partition_write(stock_partition, offset + 2, &retired, 1)'
        self.assertEqual(MAP_SOURCE.count(write), 1)
        for other in ('esp_partition_write(stock_partition, offset, &retired, 1)',
                      'esp_partition_write(stock_partition, offset + 2, &retired, 2)',
                      'esp_partition_write(stock_partition, offset + 2, head, 1)',
                      'esp_partition_erase_range(stock_partition, 0, 0x1000)'):
            self.assertTrue(map_problems(MAP_SOURCE.replace(write, other)), other)
        retire = 'storage_map_stock_record_retire(0);'
        self.assertEqual(problems(retire, False, check.STOCK_WRITER), [])
        self.assertEqual(len(problems(retire, False, 'main/purifier_select.c')), 1)
        # The read belongs to the migration and to no other source.
        call = 'storage_map_stock_records_read(0, data, 16);'
        self.assertEqual(problems(call, False, check.STOCK_READER[0]), [])
        self.assertEqual(len(problems(call, False, 'main/app_main.c')), 1)
        self.assertEqual(len(problems(call, False, check.MCU_STORE)), 1)

    def test_line_numbers(self):
        self.assertEqual(check.findings('int a;\n\nnvs_flash_erase();\n', False, LABELS, PROTECTED)[0][0], 3)

    def test_firmware_sources_are_clean(self):
        names = {path.relative_to(ROOT).as_posix() for path in check.firmware_sources()}
        self.assertLessEqual({'main/storage_map.c', 'main/wifi_broker_nvs.cpp', 'main/boot_health.c',
                              'main/boot_health_core.c', 'main/matter_runtime.cpp', 'main/app_main.c',
                              'components/time_sntp/time_sntp.c'}, names)
        result = subprocess.run([sys.executable, str(TOOL)], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == '__main__':
    unittest.main()
