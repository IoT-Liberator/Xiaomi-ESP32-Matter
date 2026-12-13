"""Which Matter clusters and device types a linked image can instantiate, read from its linker map.

The data model is built at run time by esp-matter: a cluster exists on an endpoint only where its
`esp_matter::cluster::<name>::create` function is called, and a device type only where its
`esp_matter::endpoint::<name>::create` or `add` is. The linker discards the functions nothing
calls, so the ones left in the map are the clusters and device types the image can expose. They
are compared with the lists below, which are the product's data model (docs/MATTER_FEATURES.md):
a cluster or device type that is added or removed must be added or removed here as well.

Three cluster implementations no endpoint uses were once linked all the same, and are held out
(docs/DECISIONS.md, 2026-11-30): Level Control, Scenes Management and Colour Control.
"""
import re

# Endpoint 0 (root node with the OTA requestor), 1 (air purifier), 2 (air quality sensor),
# 3 (temperature sensor), 4 (humidity sensor), 5 (electrical sensor).
DEVICE_TYPES = frozenset({
    'air_purifier', 'air_quality_sensor', 'electrical_sensor', 'humidity_sensor', 'ota_requestor',
    'root_node', 'temperature_sensor'})

# The names esp-matter gives its cluster namespaces. `concentration_measurement` is the part the
# PM2.5 cluster shares with the other concentration clusters; the vendor cluster is created with
# the generic `esp_matter::cluster::create` and has no namespace.
CLUSTERS = frozenset({
    # Endpoint 0: commissioning, access, diagnostics, time and software update.
    'access_control', 'administrator_commissioning', 'basic_information', 'descriptor',
    'general_commissioning', 'general_diagnostics', 'group_key_management', 'network_commissioning',
    'operational_credentials', 'ota_software_update_provider', 'ota_software_update_requestor',
    'time_synchronization', 'wifi_network_diagnostics',
    # Endpoint 1: the purifier.
    'binding', 'fan_control', 'groups', 'hepa_filter_monitoring', 'identify', 'mode_select', 'on_off',
    'operational_state',
    # Endpoints 2 to 5: the sensors.
    'air_quality', 'concentration_measurement', 'electrical_energy_measurement',
    'electrical_power_measurement', 'pm1_concentration_measurement', 'pm10_concentration_measurement',
    'pm25_concentration_measurement', 'power_topology',
    'relative_humidity_measurement', 'temperature_measurement'})

UNUSED_CLUSTERS = frozenset({'level_control', 'scenes_management', 'color_control'})

# The image built with the MIIO extensions adds the endpoints of the Auto curve profiles (docs/AUTO_CURVE.md,
# "Matter endpoints"): EP6, EP7 and EP10 to EP12 Mode Select, EP8 and EP9 On/Off Plug-in Unit with
# Identify, Scenes Management, Groups and On/Off. They are built cluster by cluster, so no device
# type constructor is added; Scenes Management and its implementation are in that image.
EXT_CLUSTERS = CLUSTERS | {'scenes_management'}
SCENES_OBJECTS = frozenset({
    'ScenesManagementCluster.cpp', 'SceneTableImpl.cpp', 'SceneHandlerImpl.cpp', 'ExtensionFieldSetsImpl.cpp',
    'CodegenAttributeValuePairValidator.cpp', 'attribute_value_pair_validator.cpp', 'scenes-integration.cpp'})

# The object files of their implementations, in connectedhomeip and in esp-matter's glue. None of
# them may contribute a byte of code or data.
UNUSED_OBJECTS = frozenset({
    'color-control-server.cpp', 'level-control.cpp', 'LevelControlCluster.cpp',
    'ScenesManagementCluster.cpp', 'SceneTableImpl.cpp', 'SceneHandlerImpl.cpp', 'ExtensionFieldSetsImpl.cpp',
    'CodegenAttributeValuePairValidator.cpp', 'attribute_value_pair_validator.cpp',
    # What the On/Off server compiles of its coupling to them; empty when they are held out.
    'scenes-integration.cpp', 'level-control-integration.cpp'})

_MARKER = 'Linker script and memory map'
_END = 'Cross Reference Table'
# A symbol of the memory map:        0x400d1234                _ZN10esp_matter7cluster6on_off6createE...
_SYMBOL = re.compile(r'^\s+0x[0-9a-fA-F]+\s+(_ZN10esp_matter(7cluster|8endpoint)\d+\S*)\s*$', re.MULTILINE)
# An input section, on one line or with its name on a line of its own:
#  .text.name     0x400d1234      0x4a8 esp-idf/esp_matter/libesp_matter.a(level-control.cpp.obj)
_SECTION = re.compile(r'^ (\.[^\s]+)\s+0x([0-9a-fA-F]+)\s+0x([0-9a-fA-F]+)\s+\S*\(([^()\s]+)\.o(?:bj)?\)\s*$',
                      re.MULTILINE)
# Sections that are listed with offsets but are not loaded: debug information and the Xtensa
# property tables.
_NOT_LOADED = ('.debug', '.comment', '.xt.', '.xtensa', '.stab')


def _memory_map(map_text):
    if _MARKER not in map_text:
        raise ValueError('Not a linker map')
    return map_text.split(_MARKER, 1)[1].split(_END, 1)[0]


def _nested_names(mangled):
    """The components of a mangled function name: `_ZN10esp_matter7cluster6on_off6createE...`.

    Empty for a template instance, whose name does not end where its components do (the shared
    `esp_matter::endpoint::common::create<...>` is one).
    """
    names, position = [], 3
    while position < len(mangled) and mangled[position].isdigit():
        end = position
        while end < len(mangled) and mangled[end].isdigit():
            end += 1
        length = int(mangled[position:end])
        names.append(mangled[end:end + length])
        position = end + length
    return names if mangled[position:position + 1] == 'E' else []


def linked(map_text):
    """(clusters, device types) whose esp-matter constructors the link kept."""
    clusters, device_types = set(), set()
    for match in _SYMBOL.finditer(_memory_map(map_text)):
        names = _nested_names(match.group(1))
        # esp_matter::cluster::<name>::create and esp_matter::endpoint::<name>::create or add;
        # the constructors of attributes, commands, events and features are one level deeper.
        if len(names) != 4:
            continue
        if names[1] == 'cluster' and names[3] == 'create':
            clusters.add(names[2])
        elif names[1] == 'endpoint' and names[3] in ('create', 'add'):
            device_types.add(names[2])
    return clusters, device_types


def loaded_bytes(map_text, objects):
    """Bytes of loaded sections each of the named object files contributes; absent ones are left out."""
    found = {}
    # A long section name stands on a line of its own, with the address on the next line.
    text = re.sub(r'^( \.[^\s]+)\n\s+(0x)', r'\1 \2', _memory_map(map_text), flags=re.MULTILINE)
    for match in _SECTION.finditer(text):
        name, address, size, source = match.group(1), int(match.group(2), 16), int(match.group(3), 16), match.group(4)
        if source in objects and address and size and not name.startswith(_NOT_LOADED):
            found[source] = found.get(source, 0) + size
    return found


def problems(map_text, ext=False):
    """What differs from the product's data model, as text lines; empty when nothing does.
    ext: the image built with the MIIO extensions, with the endpoints of the Auto curve profiles."""
    clusters, device_types = linked(map_text)
    found = []
    expected_clusters = EXT_CLUSTERS if ext else CLUSTERS
    unused = UNUSED_CLUSTERS - {'scenes_management'} if ext else UNUSED_CLUSTERS
    unused_objects = UNUSED_OBJECTS - SCENES_OBJECTS if ext else UNUSED_OBJECTS
    for title, actual, expected in (('cluster', clusters, expected_clusters), ('device type', device_types, DEVICE_TYPES)):
        for name in sorted(expected - actual):
            found.append(f'{title} {name}: its esp-matter constructor is not linked')
        for name in sorted(actual - expected):
            reason = 'held out of the image' if name in unused else 'not in tools/matter_clusters.py'
            found.append(f'{title} {name}: linked, but {reason}')
    for source, size in sorted(loaded_bytes(map_text, unused_objects).items()):
        found.append(f'{source}: {size} bytes of an unused cluster implementation are linked')
    return found
