"""Check the Operating Profiles and experimental selector layouts of 9004."""
import json
import os
from pathlib import Path
import re
import unittest
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
TABLE = ROOT / 'tests/fixtures/legacy_autocurve_9004.h'
MATTER = '1.6'
END = 0xFFFFFFFF


def sdk():
    explicit = os.environ.get('THREEH_CHIP_SDK')
    if explicit:
        return Path(explicit)
    matter = os.environ.get('ESP_MATTER_PATH')
    return Path(matter) / 'connectedhomeip' / 'connectedhomeip' if matter else None


def ids(text):
    return [int(v, 16) for v in re.findall(r'0x[0-9A-Fa-f]+', text)]


def table(text):
    """{'Selector'|'Switch': (device id, revision, {cluster: (features, attributes, commands)})}"""
    kinds = {}
    for kind in ('Selector', 'Switch'):
        device = re.search(r'constexpr DeviceType k%sDevice = \{(0x[0-9A-F]+), (\d+)\};' % kind, text)
        body = re.search(r'constexpr Cluster k%sClusters\[\] = \{\n(.*?)\n\};' % kind, text, re.S).group(1)
        clusters = {}
        for line in body.splitlines():
            match = re.fullmatch(r'    \{(0x[0-9A-F]{4}), (0x[0-9A-F]+), \{([^}]*)\}, \{([^}]*)\}\},', line)
            if not match:
                raise AssertionError('unexpected table line: ' + line)
            for part in (match.group(3), match.group(4)):
                if not part.endswith('kEnd'):
                    raise AssertionError('list not ended by kEnd: ' + line)
            clusters[int(match.group(1), 16)] = (int(match.group(2), 16), ids(match.group(3)),
                                                 ids(match.group(4)))
        kinds[kind] = (int(device.group(1), 16), int(device.group(2)), clusters)
    return kinds


def conforms(element, features, defined=()):
    """Whether a conformance expression holds: features by code, commands or attributes named."""
    tag = element.tag
    if tag == 'feature':
        return element.get('name') in features
    if tag in ('command', 'attribute'):
        return element.get('name') in defined
    if tag == 'andTerm':
        return all(conforms(c, features, defined) for c in element)
    if tag == 'orTerm':
        return any(conforms(c, features, defined) for c in element)
    if tag == 'notTerm':
        return not conforms(element[0], features, defined)
    if tag == 'condition':
        return False
    raise AssertionError('unknown conformance term ' + tag)


def mandatory(element, features, defined=()):
    """Mandatory under these features: M, M with a term that holds, or the first applicable
    choice of an otherwise conformance."""
    for conform in element:
        if conform.tag == 'mandatoryConform':
            return all(conforms(c, features, defined) for c in conform)
        if conform.tag == 'otherwiseConform':
            for choice in conform:
                if choice.tag == 'mandatoryConform':
                    if all(conforms(c, features, defined) for c in choice):
                        return True
                elif choice.tag == 'provisionalConform':
                    continue
                else:
                    held = all(conforms(c, features, defined) for c in choice)
                    if held:
                        return False
            return False
    return False


class LayoutTest(unittest.TestCase):
    def test_operating_profiles_fixture(self):
        # sim/purifiers/check_descriptors.py compares live descriptors with this fixture.
        fixtures = ROOT / 'tests/fixtures'
        current = json.loads((fixtures / 'purifier_endpoints_9004.json').read_text())
        self.assertEqual(current['endpoints']['1']['role'], 'control')
        self.assertEqual(current['operating_profiles']['cluster'], 0xfff2fc01)
        self.assertEqual(current['operating_profiles']['accepted_commands'], list(range(5)))

    def test_the_table_has_both_kinds_and_ends_every_list(self):
        kinds = table(TABLE.read_text())
        fixture = json.loads((ROOT / 'tests/fixtures/purifier_endpoints_9004_selectors.json').read_text())
        for name, (device, revision, clusters) in kinds.items():
            shape = fixture['shapes'][name.lower()]
            self.assertEqual([[device, revision]], shape['types'], name)
            self.assertCountEqual(clusters, shape['servers'], name)
            # Descriptor with TagList on both: the tags tell the endpoints apart.
            self.assertEqual(clusters[0x001D][0], 0x1)

    def test_the_lists_fit_their_arrays(self):
        text = TABLE.read_text()
        sizes = re.search(r'uint32_t attributes\[(\d+)\];.*uint32_t commands\[(\d+)\];', text, re.S)
        for kind in table(text).values():
            for features, attributes, commands in kind[2].values():
                self.assertLess(len(attributes), int(sizes.group(1)))
                self.assertLess(len(commands), int(sizes.group(2)))


@unittest.skipUnless(sdk(), 'needs the pinned CHIP checkout (THREEH_CHIP_SDK or ESP_MATTER_PATH)')
class DataModelTest(unittest.TestCase):
    def setUp(self):
        self.model = sdk() / 'data_model' / MATTER
        self.kinds = table(TABLE.read_text())
        self.clusters = {}
        for path in (self.model / 'clusters').glob('*.xml'):
            root = ET.parse(path).getroot()
            for cluster_id in root.iter('clusterId'):
                if cluster_id.get('id'):
                    self.clusters[int(cluster_id.get('id'), 16)] = root
        self.devices = {}
        for path in (self.model / 'device_types').glob('*.xml'):
            root = ET.parse(path).getroot()
            if root.get('id'):
                self.devices[int(root.get('id'), 16)] = root

    def features(self, cluster, bits):
        block = cluster.find('features')
        known = {} if block is None else {int(f.get('bit')): f.get('code') for f in block.findall('feature')}
        self.assertFalse([bit for bit in range(32) if bits >> bit & 1 and bit not in known])
        return {code for bit, code in known.items() if bits >> bit & 1}

    def test_device_types_and_their_revisions(self):
        for name, (device, revision, clusters) in self.kinds.items():
            root = self.devices[device]
            self.assertEqual(int(root.get('revision')), revision, name)
            required = {int(c.get('id'), 16) for c in root.find('clusters').findall('cluster')
                        if c.get('side') == 'server' and mandatory(c, ())}
            self.assertLessEqual(required, set(clusters), name)
            # Nothing that is not a server cluster of the device type or the Descriptor.
            allowed = {int(c.get('id'), 16) for c in root.find('clusters').findall('cluster')
                       if c.get('side') == 'server'} | {0x001D}
            self.assertLessEqual(set(clusters), allowed, name)

    def test_attributes_and_commands_are_the_mandatory_ones(self):
        for name, (device, revision, clusters) in self.kinds.items():
            requirements = {int(c.get('id'), 16): c for c in
                            self.devices[device].find('clusters').findall('cluster')
                            if c.get('side') == 'server'}
            for cluster_id, (bits, attributes, commands) in clusters.items():
                root = self.clusters[cluster_id]
                features = self.features(root, bits)
                extra = requirements.get(cluster_id)
                if extra is not None and extra.find('features') is not None:
                    for feature in extra.find('features').findall('feature'):
                        if mandatory(feature, ()):
                            self.assertIn(feature.get('code'), features, (name, hex(cluster_id)))
                want_attributes = {int(a.get('id'), 16) for a in root.find('attributes')
                                   if a.tag == 'attribute' and int(a.get('id'), 16) < 0xFFF8
                                   and mandatory(a, features)}
                server = [c for c in root.find('commands') if c.get('direction') == 'commandToServer'] \
                    if root.find('commands') is not None else []
                want_commands = {int(c.get('id'), 16) for c in server if mandatory(c, features)}
                if extra is not None:
                    for block, into in (('attributes', want_attributes), ('commands', want_commands)):
                        if extra.find(block) is not None:
                            for element in extra.find(block):
                                if mandatory(element, features):
                                    into.add(int(element.get('id') or element.get('code'), 16))
                self.assertEqual(set(attributes), want_attributes, (name, hex(cluster_id)))
                self.assertEqual(len(attributes), len(set(attributes)))
                self.assertEqual(set(commands), want_commands, (name, hex(cluster_id)))
                self.assertEqual(len(commands), len(set(commands)))


if __name__ == '__main__':
    unittest.main()
