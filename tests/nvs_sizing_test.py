"""The NVS sizing model: entry accounting, the record sets and their conclusions.

With NVS_HOST_CHECK set to the program built by tools/nvs-host-check.sh the model is also
compared with the NVS implementation of the pinned ESP-IDF; without it those tests are skipped.
"""
import json
import os
from pathlib import Path
import re
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import nvs_sizing as model  # noqa: E402

HOST_CHECK = os.environ.get('NVS_HOST_CHECK')
# The figures tools/nvs-host-check/nvs_store_gate.cpp measured over the NVS implementation.
STORE_GATE = os.environ.get('NVS_STORE_GATE')
ROOT = Path(__file__).resolve().parents[1]


class EntryAccountingTest(unittest.TestCase):
    def test_format_constants(self):
        self.assertEqual(model.PAGE_BYTES, 32 + 32 + model.ENTRIES_PER_PAGE * model.ENTRY_BYTES)
        self.assertEqual(model.CHUNK_MAX_BYTES, 4000)
        self.assertEqual(model.SMALL_TAILROOM_BYTES, 400)
        self.assertEqual(model.STRANDED_ENTRIES_PER_PAGE, 13)
        self.assertEqual(model.usable_entries(16), 1890)
        self.assertEqual(model.usable_entries(4), 378)

    def test_entries_of_one_value(self):
        self.assertEqual(model.entries('int'), 1)
        self.assertEqual([model.entries('str', size) for size in (0, 31, 32, 63)], [2, 2, 3, 3])
        self.assertEqual([model.entries('blob', size) for size in (0, 1, 32, 33, 512, 1904)], [2, 3, 3, 4, 18, 62])
        with self.assertRaises(ValueError):
            model.entries('float')

    def test_struct_overhead_is_connectedhomeips_estimate(self):
        self.assertEqual(model.struct_bytes(), 2)
        self.assertEqual(model.FABRIC_METADATA_MAX, 44)
        self.assertEqual(model.OPERATIONAL_KEY_MAX, 109)
        self.assertEqual(model.ACL_ENTRY_MAX, 103)
        self.assertEqual(model.SESSION_STATE_MAX, 74)
        self.assertEqual(model.SCOPED_NODE_MAX, 19)
        self.assertEqual(model.session_index_max(8), 486)
        self.assertEqual(model.fabric_index_max(8), 28)
        self.assertEqual(model.COMMIT_MARKER_MAX, 36)
        self.assertEqual(model.BINDING_ENTRY_MAX, 44)
        self.assertEqual(model.WIFI_JOURNAL_REQUIRED_AVAILABLE, 146)
        # The stored-subscription bound with every path of the pools is the SDK's own formula.
        self.assertEqual(model.subscription_max(72, 72), model.struct_bytes(19, 4, 2, 2, 1, 2 * model.struct_bytes(29 * 72)))

    def test_page_by_page_placement(self):
        pages = model.Pages()
        for kind, size in (('int', 0), ('int', 0), ('str', 10), ('blob', 100), ('blob', 0), ('blob', 4500)):
            pages.write(kind, size)
        # One namespace entry, 1 + 2 + 6 + 2 entries, then a blob in two chunks and its index.
        # The NVS implementation gives the same 156 entries on 2 pages (tools/nvs-host-check.sh).
        self.assertEqual((pages.used, pages.pages), (156, 2))

    def test_a_blob_does_not_start_in_a_short_tail(self):
        pages = model.Pages()
        for _ in range(115):
            pages.write('int')
        pages.write('blob', 400)        # 10 entries of tailroom: below a tenth of a page, and too small
        self.assertEqual((pages.pages, pages.next, pages.used), (2, 15, 130))
        pages = model.Pages()
        for _ in range(115):
            pages.write('int')
        pages.write('blob', 64)         # fits the tail: stays
        self.assertEqual((pages.pages, pages.next), (1, 119))
        pages = model.Pages()
        for _ in range(100):
            pages.write('int')
        pages.write('blob', 1000)       # 25 entries of tailroom: split over two pages
        self.assertEqual((pages.pages, pages.used), (2, 100 + 26 + 8 + 1))

    def test_fixed_values_and_strings_move_to_the_next_page_whole(self):
        pages = model.Pages()
        for _ in range(125):
            pages.write('int')
        pages.write('str', 40)
        self.assertEqual((pages.pages, pages.next), (2, 3))

    def test_pages_needed_keeps_room_for_a_rewrite(self):
        self.assertEqual(model.capacity_with_headroom(16, 0), 15 * 113)
        self.assertEqual(model.capacity_with_headroom(4, 62), 277)
        self.assertEqual(model.pages_needed(1, 1), 2)
        self.assertEqual(model.pages_needed(277, 62), 4)
        self.assertEqual(model.pages_needed(278, 62), 5)
        for live in range(0, 3000, 37):
            pages = model.pages_needed(live, 20)
            self.assertGreaterEqual(model.capacity_with_headroom(pages, 20), live)
            self.assertLess(model.capacity_with_headroom(pages - 1, 20), max(live, 1))


class RecordSetTest(unittest.TestCase):
    def test_record_sets_are_well_formed(self):
        for fabrics in range(1, 9):
            for worst in (False, True):
                for record in model.matter_records(fabrics, worst):
                    self.assertIn(record.kind, ('int', 'str', 'blob'))
                    self.assertIn(record.size_class, (model.SOURCE, model.COMPUTED, model.ASSUMED))
                    self.assertIn(record.count_class, (model.SOURCE, model.COMPUTED, model.ASSUMED))
                    self.assertGreater(record.count, 0)
                    self.assertGreaterEqual(record.size, 0)

    def test_worst_case_is_never_below_typical_and_grows_with_fabrics(self):
        previous = (0, 0)
        for fabrics in range(1, 9):
            typical = model.total(model.matter_records(fabrics, False))[0]
            worst = model.total(model.matter_records(fabrics, True))[0]
            self.assertGreater(worst, typical)
            self.assertGreater(typical, previous[0])
            self.assertGreater(worst, previous[1])
            previous = (typical, worst)

    def test_worst_case_sizes_come_from_source(self):
        # Only the allowance for code-driven cluster attributes and a few counts are assumed. The
        # records of the group store are computed: their fields were walked, their counts are source.
        _, _, classes = model.total(model.matter_records(8, True))
        self.assertLess(classes[model.ASSUMED], 80)
        self.assertGreater(classes[model.SOURCE], 1100)
        self.assertGreater(classes[model.SOURCE] + classes[model.COMPUTED], 3000)
        # esp-matter sizes the group store for twenty groups per fabric, each with a key mapping.
        self.assertEqual(model.GROUPS_PER_FABRIC, 20)
        groups = {record.name: record for record in model.matter_records(1, True) if record.name.startswith('f/<i>/g')}
        self.assertEqual([groups[name].count for name in ('f/<i>/g/<g> groups', 'f/<i>/g/<g>/e/<e> group endpoints',
                                                          'f/<i>/gk/<m> group key map')], [20, 20, 20])

    def test_matter_storage_conclusion(self):
        rows = model.matter_summary(pages=16)
        self.assertEqual([row['typical']['entries'] for row in rows], [155, 242, 329, 417, 504, 591, 678, 766])
        self.assertEqual([row['worst']['entries'] for row in rows], [512, 884, 1256, 1629, 2002, 2374, 2747, 3119])
        self.assertEqual([row['typical']['pages_needed'] for row in rows], [3, 4, 5, 5, 6, 7, 8, 8])
        self.assertEqual([row['worst']['pages_needed'] for row in rows], [6, 10, 13, 17, 20, 23, 27, 30])
        eight = rows[-1]
        # Eight typical fabrics take half of the 16 pages; eight fabrics with every table full at
        # the largest sizes the code can store do not fit, three do (twenty groups per fabric).
        self.assertLessEqual(eight['typical']['pages_needed'], 8)
        self.assertGreater(eight['worst']['pages_needed'], 16)
        self.assertEqual(max(row['fabrics'] for row in rows if row['worst']['pages_needed'] <= 16), 3)
        # One subscription may hold every path of the pools: the largest record of the worst case.
        self.assertEqual([model.largest_subscription_entries(n) for n in (1, 8)], [22, 136])
        self.assertEqual(eight['worst']['largest_record'], 136)

    def test_ext_image_groups_and_scenes(self):
        # The image built with the MIIO extensions: 48 groups per fabric on three endpoints, scenes on EP8 and
        # EP9 at the largest serialized size. Typical fabrics store neither and are unchanged.
        self.assertEqual(model.EXT_GROUPS_PER_FABRIC, 48)
        records = {record.name: record for record in model.matter_records(2, True, True)}
        self.assertEqual(records['f/<i>/g/<g> groups'].count, 96)
        self.assertEqual(records['f/<i>/g/<g>/e/<e> group endpoints'].count, 288)
        self.assertEqual(records['f/<i>/e/<e>/sc/<k> scenes'].count, 2 * 14)
        eight = {record.name: record for record in model.matter_records(8, True, True)}
        self.assertEqual(eight['f/<i>/e/<e>/sc/<k> scenes'].count, 32)   # 16 per endpoint at most
        rows = model.matter_summary(pages=16, ext=True)
        self.assertEqual([row['typical']['entries'] for row in rows],
                         [row['typical']['entries'] for row in model.matter_summary(pages=16)])
        self.assertEqual([row['worst']['entries'] for row in rows], [1238, 2330, 3322, 4275, 5228, 6180, 7133, 8085])
        self.assertEqual(max(row['fabrics'] for row in rows if row['worst']['pages_needed'] <= 16), 1)
        gate = model.gate_summary()
        self.assertEqual((gate['ext_admitted_typical'], gate['ext_admitted_worst']), (8, 2))
        self.assertEqual((gate['admitted_typical'], gate['admitted_worst']), (8, 4))

    def test_stock_nvs_holds_system_storage_with_margin(self):
        system = model.system_summary(pages=4)
        self.assertEqual((system['entries'], system['usable'], system['capacity'], system['margin']),
                         (212, 378, 277, 65))
        self.assertEqual(system['largest_record'], 62)      # the PHY calibration data
        # Half of the content is the assumed footprint of the Wi-Fi library; the margin holds
        # up to the top of its plausible range (130 entries instead of 100).
        self.assertEqual(system['by_class'][model.ASSUMED], 100 + 4 + 9)
        self.assertGreaterEqual(system['margin'], 130 - 100)
        names = ' '.join(record.name + record.note for record in model.system_records())
        for moved in ('wifi_broker', 'chip-factory', 'xiaomi'):
            self.assertNotIn(moved, names)
        self.assertIn('boot_health', names)

    def test_device_records_fit_the_registered_range_with_margin(self):
        device = model.device_summary(pages=5)
        self.assertEqual(device['entries'], 73)  # at the peak of a renewal of the factory record
        self.assertEqual((device['capacity'], device['margin']), (434, 361))
        self.assertEqual((device['usable'], device['journal_limit'], device['journal_margin']), (504, 358, 285))
        # More than two pages to spare under either floor, and nothing rests on an assumption.
        self.assertGreater(min(device['margin'], device['journal_margin']), 2 * 126)
        self.assertEqual(device['by_class'][model.ASSUMED], 0)
        self.assertEqual(model.journal_limit(4), 232)
        names = ' '.join(record.name + record.note for record in model.device_records())
        for present in ('wifi_broker', 'chip-factory', 'xiaomi'):
            self.assertIn(present, names)
        # No attestation material: that is part of the image.
        for absent in ('dac', 'pai', 'cert'):
            self.assertNotIn(absent, names)

    def test_generated_factory_record_is_the_firmwares(self):
        """The model lists exactly the keys main/factory_record.c writes, at their sizes."""
        source = (ROOT / 'main' / 'factory_record.c').read_text()
        header = (ROOT / 'main' / 'factory_record.h').read_text()
        glue = (ROOT / 'main' / 'matter_factory.cpp').read_text()
        written = set(re.findall(r'copy_(?:u32|text|blob)\(handle, "([^"]+)"', source))
        written.update(re.findall(r'#define FACTORY_RECORD_(?:NEXT_|RENEW_)?KEY "([^"]+)"', header))
        modelled = set()
        for record in model.device_records():
            if record.name.startswith('chip-factory: '):
                modelled.update(name.strip() for name in record.name.split(': ', 1)[1].split(','))
        self.assertEqual(modelled, written)
        self.assertEqual(len(written), 15)
        sizes = {record.name.split(': ', 1)[1]: record.size for record in model.device_records()
                 if record.name.startswith('chip-factory: ')}
        self.assertIn(f'_Static_assert(SEAL_BYTES == {sizes["3h-record"]},', source)
        self.assertEqual(sizes['3h-record'], model.FACTORY_SEAL_BYTES)
        text = lambda name: re.search(rf'constexpr char {name}\[\] = "([^"]*)";', glue).group(1)  # noqa: E731
        self.assertEqual(sizes['vendor-name'], len(text('kVendorName')))
        import subprocess
        import os
        for rvc, model_id in ((0, "zhimi.airpurifier.mb3"), (1, "mijia.vacuum.v2")):
            profile = subprocess.check_output(
                [os.environ.get("CC", "cc"), "-E", "-P", "-x", "c",
                 f"-DMIOT_PRODUCT_MJSTG1={rvc}", "-I", ROOT / "main", "-"],
                input='#include "miot_product.h"\nMIOT_PRODUCT_MODEL\nMIOT_PRODUCT_NAME\nMIOT_HARDWARE_NAME\n',
                text=True)
            selected, product, board = re.findall(r'"([^"]+)"', profile)
            self.assertEqual(selected, model_id)
            per_model = {record.name: record.size for record in model.device_records(model_id)}
            self.assertEqual(per_model['chip-factory: product-name'], len(product))
            self.assertEqual(per_model['chip-factory: hw-ver-str'], len(board))
        self.assertIn('char serial[13];', glue)
        self.assertEqual(sizes['serial-num'], 12)
        self.assertEqual(sizes['salt'], 44)       # base64 of 32 bytes
        self.assertEqual(sizes['verifier'], 132)  # base64 of 97 bytes
        self.assertEqual(sizes['rd-id-uid'], int(re.search(r'#define FACTORY_RECORD_UNIQUE_ID_BYTES (\d+)', header).group(1)))
        # 42 entries at the peak of a renewal: two seals of 8, the verifier 6, the salt and the
        # unique id 3 each, four texts of 2, six integers (33 outside a renewal).
        self.assertEqual(sizes['3h-next'], model.FACTORY_SEAL_BYTES)
        entries = sum(model.entries(record.kind, record.size) * record.count
                      for record in model.device_records() if record.name.startswith('chip-factory: '))
        self.assertEqual(entries, 42)

    def test_reserve_is_derived_and_the_firmware_uses_it(self):
        # The reserve of main/matter_store_rule.h, figure by figure, from the record sizes.
        self.assertEqual(model.session_index_max(8), 486)
        self.assertEqual(model.GATE_REWRITE_ENTRIES, 18 + 14)         # the session index, split over every page
        self.assertEqual(model.GATE_INTERNAL_ENTRIES, 3 + 4 + 3 + 7 + 1 + 2)
        self.assertEqual(model.GATE_CHAINS, {'session': 3 + 14, 'key set': 3 + 6, 'group': 4})
        self.assertEqual((model.GATE_CHAIN_STEP, model.GATE_CHAIN_ENTRIES), (8, 24))
        self.assertEqual(model.GATE_COMMIT_ENTRIES, 3 * 15 + 4 + 6)
        self.assertEqual(model.GATE_ACL_ENTRIES, 4 * 6)
        self.assertEqual(model.GATE_ADD_ENTRIES, 55 + 3 * 6)
        self.assertEqual(model.GATE_GROWTH_ENTRIES, 4 + 2 * (5 + 3) + 2 * 6)
        self.assertEqual(model.GATE_FIRST_START_ENTRIES, 21)
        header = (ROOT / 'main/matter_store_rule.h').read_text()
        defined = {name: int(value) for name, value in re.findall(r'#define MATTER_STORE_(\w+) (\d+)u', header)}
        self.assertEqual(defined, {
            'PAGE_ENTRIES': model.ENTRIES_PER_PAGE, 'STRANDED_ENTRIES': model.STRANDED_ENTRIES_PER_PAGE,
            'UNSPLIT_BLOB_BYTES': model.UNSPLIT_BLOB_BYTES, 'REWRITE_ENTRIES': model.GATE_REWRITE_ENTRIES,
            'INTERNAL_ENTRIES': model.GATE_INTERNAL_ENTRIES, 'CHAIN_ENTRIES': model.GATE_CHAIN_ENTRIES,
            'CHAIN_STEP': model.GATE_CHAIN_STEP, 'COMMIT_ENTRIES': model.GATE_COMMIT_ENTRIES,
            'ACL_ENTRIES': model.GATE_ACL_ENTRIES, 'ADD_ENTRIES': model.GATE_ADD_ENTRIES,
            'GROWTH_ENTRIES': model.GATE_GROWTH_ENTRIES, 'MAX_FABRICS': model.MAX_FABRICS})
        # The journal's own floor is the broker's constant.
        self.assertIn('kRequiredAvailableEntries = (kBlobSize + 31) / 32 + 4 + 126', (ROOT / 'main/wifi_broker_nvs.h').read_text())
        # Every chain fits the allowance, and the record that follows a first one fits one step.
        self.assertLessEqual(max(model.GATE_CHAINS.values()), model.GATE_CHAIN_ENTRIES)
        self.assertLessEqual(model.entries('blob', model.SCOPED_NODE_MAX), model.GATE_CHAIN_STEP)

    def test_floor_places_every_must_succeed_record(self):
        # With the floor available NVS is certain to place each record the stack cannot do without,
        # however the unused entries are spread over the pages.
        stock = model.gate_floor(16)
        self.assertEqual(stock, 13 * 15 + 32)
        must = [('blob', model.CERT_MAX), ('blob', model.FABRIC_METADATA_MAX), ('blob', model.OPERATIONAL_KEY_MAX),
                ('blob', model.ACL_ENTRY_MAX), ('blob', model.fabric_index_max(8)), ('blob', model.COMMIT_MARKER_MAX),
                ('blob', model.LAST_KNOWN_GOOD_TIME_MAX), ('blob', 8), ('blob', 4), ('blob', 2), ('int', 0), ('str', 16),
                ('blob', model.session_index_max(8)), ('blob', model.GROUP_RECORD_MAX), ('blob', 44),
                ('blob', model.OTA_PROVIDER_MAX * 8 + 2)]
        for kind, size in must:
            self.assertLessEqual(model.placement(kind, size, 16), stock, (kind, size))
        self.assertEqual(model.placement('blob', 400, 16), 196)
        self.assertEqual(model.placement('int', 0, 16), 1)
        self.assertEqual(model.cost('blob', 4242, 16), 135 + 14)

    def test_fabrics_admitted_by_remaining_room(self):
        gate = model.gate_summary()
        self.assertEqual((gate['floor'], gate['reserve']), (227, [326 + 24 * n for n in range(9)]))
        # On the 16 pages of `coredump`: every typical fabric up to the eighth; fabrics that fill
        # every table to its limit up to the fourth.
        self.assertEqual((gate['admitted_typical'], gate['admitted_worst']), (8, 4))
        # The arithmetic, fabric by fabric: what is available when the next one asks, and what it needs.
        rows = model.matter_summary(16)
        for existing in range(8):
            used = rows[existing - 1]['typical']['entries'] if existing else model.GATE_UNCOMMISSIONED_ENTRIES
            needed = 73 + 326 + 24 * (existing + 1) + 32 * (existing + 1)
            self.assertGreaterEqual(1890 - used, needed)
            self.assertTrue(model.gate_admits(16, existing, 1890 - used))
        self.assertFalse(model.gate_admits(16, 8, 1890))                       # the table is full at eight
        self.assertEqual([model.gate_admits(16, n, 1890 - (rows[n - 1]['worst']['entries'] if n else 31)) for n in range(6)],
                         [True, True, True, True, False, False])
        # "If exactly five fit, stop at four": the exact boundary of the rule.
        for existing in (0, 3, 7):
            needed = 73 + 326 + 24 * (existing + 1) + 32 * (existing + 1)
            self.assertTrue(model.gate_admits(16, existing, needed))
            self.assertFalse(model.gate_admits(16, existing, needed - 1))
        # The figures the documentation gives for the last fabric admitted of each kind.
        self.assertEqual((1890 - rows[6]['typical']['entries'], 73 + 326 + 24 * 8 + 32 * 8), (1212, 847))
        self.assertEqual((1890 - rows[3]['worst']['entries'], 73 + 326 + 24 * 5 + 32 * 5), (261, 679))

    def test_classification_names_every_modelled_record(self):
        # Every record of the model has a class in the firmware's rule: the unit test of the rule
        # (tests/storage_map_test.c) pins the class of each key family named here.
        test = (ROOT / 'tests/storage_map_test.c').read_text()
        for family in ('g/fidx', 'g/lkgt', 'g/gdc', 'g/gcc', 'g/im/ec', 'g/sum', 'g/fs/c', 'g/gfl', 'g/sri', 'g/bt',
                       'g/su/', 'g/a/', 'g/ts/', 'g/o/', 'f/1/n', 'f/2/r', 'f/2/m', 'f/2/o', 'f/2/ac/0/', 'f/2/k/',
                       'f/2/gk/', 'f/2/g/1f/e/', 'f/2/g/1f"', 'f/2/g"', 'chip-config', 'chip-counters', 'esp_matter_kvs'):
            self.assertIn(family, test, family)


@unittest.skipUnless(STORE_GATE, 'NVS_STORE_GATE is not set: run tools/nvs-host-check.sh with an ESP-IDF checkout')
class StoreGateTest(unittest.TestCase):
    """What the firmware's gate did over the NVS implementation, against the model."""

    def setUp(self):
        self.measured = json.loads(Path(STORE_GATE).read_text())

    def test_every_check_held(self):
        self.assertEqual(self.measured['failures'], 0)
        self.assertEqual(self.measured['gate']['untracked'], 0)
        self.assertGreater(self.measured['gate']['refused'], 1000)

    def test_admitted_fabrics_are_the_models(self):
        gate = model.gate_summary()
        measured = self.measured['store']
        # The invariant's figures: eight typical fabrics, four with every table full.
        self.assertEqual((measured['typical']['admitted'], measured['worst']['admitted']), (8, 4))
        self.assertEqual(measured['typical']['admitted'], gate['admitted_typical'])
        self.assertEqual(measured['worst']['admitted'], gate['admitted_worst'])
        for kind in ('typical', 'worst'):
            row = measured[kind]
            self.assertEqual(row['reserve'], gate['reserve'][row['admitted']])
            # Adding a fabric never took more than the rule sets aside for it.
            self.assertLessEqual(row['add_entries'], model.GATE_ADD_ENTRIES + 6)
        # Typical fabrics were refused nothing; at the point of refusal the reserve was whole
        # but for the chain steps.
        self.assertEqual(measured['typical']['refused_operations'], 0)
        self.assertGreaterEqual(measured['boundary_available'] + model.GATE_CHAIN_ENTRIES,
                                measured['worst']['reserve'])
        self.assertGreater(measured['updates_admitted'], 0)
        self.assertGreater(measured['power_cuts'], 3000)
        self.assertGreater(measured['churn_refused'], 1000)

    def test_no_instant_of_a_blob_replacement_loses_the_value(self):
        # Acceptance, over the NVS the firmware compiles (tools/nvs_page_fix.cmake): power lost at
        # any instant of a replacement leaves the old or the new value, also in the power-loss sweep.
        self.assertEqual(self.measured['blob_replacement']['instants_that_lose_the_value'], 0)
        self.assertEqual(self.measured['blob_replacement']['lost_in_the_power_loss_sweeps'], 0)
        self.assertGreater(self.measured['blob_replacement']['operations'], 0)


@unittest.skipUnless(os.environ.get('NVS_PAGE_PINNED'),
                     'NVS_PAGE_PINNED is not set: run tools/nvs-host-check.sh with an ESP-IDF checkout')
class PinnedPageTest(unittest.TestCase):
    def test_the_pinned_page_loses_a_blob_at_one_instant_of_its_replacement(self):
        # Characterization, apart from the acceptance: ESP-IDF's own page has the defect the
        # correction closes. Should it stop, ESP-IDF changed and the correction may go.
        with open(os.environ['NVS_PAGE_PINNED']) as report:
            measured = json.load(report)
        self.assertEqual(measured['blob_replacement']['instants_that_lose_the_value'], 1)
        self.assertEqual(measured['failures'], 0)


@unittest.skipUnless(HOST_CHECK, 'NVS_HOST_CHECK is not set: run tools/nvs-host-check.sh with an ESP-IDF checkout')
class ImplementationTest(unittest.TestCase):
    def test_small_example(self):
        values = [('int', 0), ('str', 10), ('blob', 100), ('blob', 0), ('blob', 4500)]
        result = model.replay(HOST_CHECK, values, 4, 3)
        self.assertEqual((result['used_entries'], result['pages_after_fill']), model.first_fill(values))
        self.assertEqual((result['fill_failed_at'], result['churn_failed_at'], result['unreadable']), (-1, -1, 0))

    def test_model_matches_the_implementation(self):
        report, problems = model.host_check(HOST_CHECK, rounds=10)
        self.assertEqual(problems, [])
        self.assertEqual(len(report), 12)

    def test_eight_worst_case_fabrics_do_not_fit_sixteen_pages(self):
        values = model.synthetic(model.matter_records(8, True))
        result = model.replay(HOST_CHECK, values, 16, 0)
        self.assertNotEqual(result['fill_failed_at'], -1)
        values = model.synthetic(model.matter_records(8, False))
        result = model.replay(HOST_CHECK, values, 16, 20)
        self.assertEqual((result['fill_failed_at'], result['churn_failed_at'], result['unreadable']), (-1, -1, 0))


if __name__ == '__main__':
    unittest.main()
