"""The clusters and device types of a linked image, as tools/verify-firmware.py reads them from its map."""
from pathlib import Path
import re
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import matter_clusters  # noqa: E402


def cluster(name):
    return f'_ZN10esp_matter7cluster{len(name)}{name}6createEPjPNS1_8config_tEh'


def device_type(name, function='create'):
    return f'_ZN10esp_matter8endpoint{len(name)}{name}{len(function)}{function}EPjPNS1_6configEhPv'


def linker_map(clusters=matter_clusters.CLUSTERS, device_types=matter_clusters.DEVICE_TYPES, extra=''):
    lines = ['Discarded input sections', '',
             ' .text._ZN10esp_matter7cluster13color_control6createEPjPNS1_8config_tEh',
             '                0x00000000       0x9a esp-idf/esp_matter/libesp_matter.a(esp_matter_cluster.cpp.obj)',
             '                0x00000000                ' + cluster('color_control'),
             '', 'Linker script and memory map', '']
    address = 0x400d1000
    for name in sorted(clusters):
        lines += [' .text.' + cluster(name),
                  f'                0x{address:08x}       0x40 esp-idf/esp_matter/libesp_matter.a(esp_matter_cluster.cpp.obj)',
                  f'                0x{address:08x}                {cluster(name)}']
        address += 0x40
    for name in sorted(device_types):
        lines += [f' .text.short    0x{address:08x}       0x40 esp-idf/esp_matter/libesp_matter.a(esp_matter_endpoint.cpp.obj)',
                  f'                0x{address:08x}                {device_type(name)}',
                  f'                0x{address + 0x20:08x}                {device_type(name, "add")}']
        address += 0x40
    return '\n'.join(lines) + '\n' + extra + '\nCross Reference Table\n\n' + cluster('level_control') + '    libmain.a(x.o)\n'


class MatterClustersTest(unittest.TestCase):
    def test_the_product_lists_do_not_name_the_unused_clusters(self):
        self.assertEqual(matter_clusters.UNUSED_CLUSTERS, {'level_control', 'scenes_management', 'color_control'})
        self.assertFalse(matter_clusters.UNUSED_CLUSTERS & matter_clusters.CLUSTERS)
        for used in ('fan_control', 'hepa_filter_monitoring', 'air_quality', 'pm25_concentration_measurement',
                     'temperature_measurement', 'relative_humidity_measurement', 'on_off', 'mode_select',
                     'general_commissioning', 'network_commissioning', 'operational_credentials',
                     'administrator_commissioning', 'ota_software_update_requestor'):
            self.assertIn(used, matter_clusters.CLUSTERS)

    def test_the_product_map_passes(self):
        text = linker_map()
        self.assertEqual(matter_clusters.linked(text), (set(matter_clusters.CLUSTERS), set(matter_clusters.DEVICE_TYPES)))
        self.assertEqual(matter_clusters.problems(text), [])

    def test_discarded_sections_and_the_cross_reference_do_not_count(self):
        clusters, _ = matter_clusters.linked(linker_map())
        self.assertNotIn('color_control', clusters)
        self.assertNotIn('level_control', clusters)

    def test_a_missing_used_cluster_is_reported(self):
        text = linker_map(clusters=matter_clusters.CLUSTERS - {'fan_control'},
                          device_types=matter_clusters.DEVICE_TYPES - {'air_purifier'})
        self.assertEqual(matter_clusters.problems(text), [
            'cluster fan_control: its esp-matter constructor is not linked',
            'device type air_purifier: its esp-matter constructor is not linked'])

    def test_a_linked_unused_or_unlisted_cluster_is_reported(self):
        text = linker_map(clusters=matter_clusters.CLUSTERS | {'scenes_management', 'door_lock'},
                          device_types=matter_clusters.DEVICE_TYPES | {'dimmable_light'})
        self.assertEqual(matter_clusters.problems(text), [
            'cluster door_lock: linked, but not in tools/matter_clusters.py',
            'cluster scenes_management: linked, but held out of the image',
            'device type dimmable_light: linked, but not in tools/matter_clusters.py'])

    def test_constructors_one_level_deeper_and_templates_are_not_clusters(self):
        extra = '\n'.join([
            '                0x400e0000                _ZN10esp_matter7cluster13level_control9attribute16create_max_levelEPjh',
            '                0x400e0010                _ZN10esp_matter7cluster17scenes_management7feature11scene_names3addEPj',
            '                0x400e0020                _ZN10esp_matter8endpoint6common6createINS0_12air_purifier6configEEEPjS5_PT_hPvPFiS5_S7_E',
            '                0x400e0030                _ZN10esp_matter7cluster6createEPjmh'])
        text = linker_map(extra=extra)
        self.assertEqual(matter_clusters.linked(text), (set(matter_clusters.CLUSTERS), set(matter_clusters.DEVICE_TYPES)))

    def test_loaded_bytes_of_an_unused_implementation_are_reported(self):
        extra = '\n'.join([
            ' .text._ZN18ColorControlServer19updateHueSatCommandEt',
            '                0x400e1000      0x2ce esp-idf/esp_matter/libesp_matter.a(color-control-server.cpp.obj)',
            ' .bss._ZL10stateTable',
            '                0x3ffb2000      0x1e0 esp-idf/esp_matter/libesp_matter.a(level-control.cpp.obj)',
            ' .ctors         0x3f41f254        0x4 esp-idf/esp_matter/libesp_matter.a(level-control.cpp.obj)',
            # Not loaded, or not there: debug information, property tables, empty and unplaced sections.
            ' .debug_info    0x0012a000     0x4000 esp-idf/esp_matter/libesp_matter.a(scenes-integration.cpp.obj)',
            ' .xt.prop._ZN4chip6scenes3FooEv',
            '                0x00045000       0x18 esp-idf/esp_matter/libesp_matter.a(SceneTableImpl.cpp.obj)',
            ' .comment       0x00000000       0x30 esp-idf/esp_matter/libesp_matter.a(SceneHandlerImpl.cpp.obj)',
            ' .text          0x400e2000        0x0 esp-idf/esp_matter/libesp_matter.a(level-control-integration.cpp.obj)',
            ' .text.x        0x00000000       0x20 esp-idf/esp_matter/libesp_matter.a(ExtensionFieldSetsImpl.cpp.obj)',
            # Another object file whose name only contains one of the names.
            ' .text.y        0x400e3000       0x20 esp-idf/esp_matter/libesp_matter.a(not-level-control.cpp.obj)'])
        text = linker_map(extra=extra)
        self.assertEqual(matter_clusters.loaded_bytes(text, matter_clusters.UNUSED_OBJECTS),
                         {'color-control-server.cpp': 0x2ce, 'level-control.cpp': 0x1e4})
        self.assertEqual(matter_clusters.problems(text), [
            'color-control-server.cpp: 718 bytes of an unused cluster implementation are linked',
            'level-control.cpp: 484 bytes of an unused cluster implementation are linked'])

    def test_the_ext_image_has_scenes_management(self):
        # The image built with the MIIO extensions: Scenes Management and its implementation are in it; Level
        # Control and Colour Control stay out.
        self.assertEqual(matter_clusters.EXT_CLUSTERS - matter_clusters.CLUSTERS, {'scenes_management'})
        objects = '\n'.join([
            ' .text.a        0x400e1000      0x100 esp-idf/esp_matter/libesp_matter.a(SceneTableImpl.cpp.obj)',
            ' .text.b        0x400e1100      0x100 esp-idf/esp_matter/libesp_matter.a(scenes-integration.cpp.obj)'])
        text = linker_map(clusters=matter_clusters.EXT_CLUSTERS, extra=objects)
        self.assertEqual(matter_clusters.problems(text, ext=True), [])
        self.assertEqual(matter_clusters.problems(text), [
            'cluster scenes_management: linked, but held out of the image',
            'SceneTableImpl.cpp: 256 bytes of an unused cluster implementation are linked',
            'scenes-integration.cpp: 256 bytes of an unused cluster implementation are linked'])
        self.assertEqual(matter_clusters.problems(linker_map(), ext=True), [
            'cluster scenes_management: its esp-matter constructor is not linked'])
        level = linker_map(clusters=matter_clusters.EXT_CLUSTERS | {'level_control'}, extra=(
            ' .text.c        0x400e1200       0x20 esp-idf/esp_matter/libesp_matter.a(level-control.cpp.obj)'))
        self.assertEqual(matter_clusters.problems(level, ext=True), [
            'cluster level_control: linked, but held out of the image',
            'level-control.cpp: 32 bytes of an unused cluster implementation are linked'])

    def test_text_that_is_not_a_map_is_rejected(self):
        with self.assertRaises(ValueError):
            matter_clusters.problems('Memory Configuration\n')


class ApplicationSourcesTest(unittest.TestCase):
    """The lists against the sources that build the data model at start-up."""

    # The endpoints of the Auto curve profiles, in the image built with the MIIO extensions only.
    EXT_SOURCES = ('matter_autocurve.cpp', 'matter_autocurve_check.cpp')

    def setUp(self):
        paths = sorted((ROOT / 'main').glob('*.cpp'))
        self.sources = '\n'.join(path.read_text() for path in paths if path.name not in self.EXT_SOURCES)
        self.ext_sources = '\n'.join((ROOT / 'main' / name).read_text() for name in self.EXT_SOURCES)

    def test_every_cluster_and_device_type_the_application_creates_is_listed(self):
        clusters = set(re.findall(r'\bcluster::([a-z0-9_]+)::create\(', self.sources))
        device_types = set(re.findall(r'\bendpoint::([a-z0-9_]+)::create\(', self.sources))
        self.assertTrue(clusters and device_types)
        self.assertLessEqual(clusters, matter_clusters.CLUSTERS)
        self.assertLessEqual(device_types, matter_clusters.DEVICE_TYPES)
        # Fan Control and the sensor clusters come with their device types.
        for name in ('on_off', 'mode_select', 'hepa_filter_monitoring', 'pm25_concentration_measurement'):
            self.assertIn(name, clusters)
        self.assertIn('air_purifier', device_types)

    def test_the_ext_sources_create_only_listed_clusters(self):
        clusters = set(re.findall(r'\bcluster::([a-z0-9_]+)::create\(', self.ext_sources))
        self.assertEqual(clusters, {'descriptor', 'mode_select', 'identify', 'scenes_management', 'groups',
                                    'on_off'})
        self.assertLessEqual(clusters, matter_clusters.EXT_CLUSTERS)
        self.assertNotRegex(self.ext_sources, r'\bendpoint::[a-z0-9_]+::create\(')
        for name in ('level_control', 'color_control', 'LevelControl', 'ColorControl'):
            self.assertNotIn(name, self.ext_sources)
        # Only the image built with the MIIO extensions turns Scenes Management on.
        catalog = (ROOT / 'tools/product_catalog.py').read_text()
        self.assertIn('CONFIG_SUPPORT_SCENES_CLUSTER=y', catalog)

    def test_the_application_names_none_of_the_unused_clusters(self):
        for name in ('level_control', 'scenes_management', 'color_control', 'LevelControl', 'ScenesManagement',
                     'ColorControl'):
            self.assertNotIn(name, self.sources)

    def test_the_three_options_are_off(self):
        defaults = (ROOT / 'sdkconfig.defaults').read_text()
        for option in ('LEVEL_CONTROL', 'SCENES', 'COLOR_CONTROL'):
            self.assertIn(f'\nCONFIG_SUPPORT_{option}_CLUSTER=n\n', defaults)


if __name__ == '__main__':
    unittest.main()
