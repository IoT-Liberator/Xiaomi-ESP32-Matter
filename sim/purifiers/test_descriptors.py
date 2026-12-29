"""Cross-check the endpoint contracts with the firmware registry and decoded reports."""

from contextlib import redirect_stderr, redirect_stdout
from io import StringIO
from pathlib import Path
import subprocess
import unittest
from unittest.mock import patch

from sim.purifiers.check_descriptors import (
    CONTRACT, DESCRIPTOR, GLOBALS, LEGACY, PROFILES, main, snapshots, verify, version,
)
from sim.purifiers.peer import PRODUCTS

ROOT = Path(__file__).resolve().parents[2]
OPRF = PROFILES["cluster"]


def fresh_flash(*, legacy=False, safe=False, internal=False, particles="none"):
    """Build a clean simulated capture for mutation tests without a live emulator."""
    data = {}
    contract = LEGACY if legacy else CONTRACT
    for key, role in contract["endpoints"].items():
        ep = int(key)
        shape = contract["shapes"][role["shape"]]
        if safe and shape["visibility"] != "always":
            continue
        if not internal and shape["visibility"] == "internal":
            continue
        servers = list(shape["servers"])
        if role["shape"] == "control" and not (legacy or safe):
            servers.append(OPRF)
        if role["shape"] == "air":
            for name, cluster in shape["optional"].items():
                if particles in (name, "both"):
                    servers.append(cluster)
            for cluster in servers:
                if cluster not in (3, DESCRIPTOR):
                    data[ep, cluster, 0] = None
                if cluster in (0x042A, 0x042C, 0x042D):
                    data[ep, cluster, 8] = 4
        for attr, value in enumerate([shape["types"], servers, shape.get("clients", []), []]):
            data[ep, DESCRIPTOR, attr] = value
        if "tag" in role:
            data[ep, DESCRIPTOR, 4] = [[None, *role["tag"]]]
        if "description" in role:
            data[ep, 0x50, 0] = role["description"]
    data[0, DESCRIPTOR, 3] = sorted({ep for ep, _, _ in data} - {0})
    vendor = contract["vendor"]
    data[1, vendor["cluster"], 65529] = vendor["accepted_commands"]
    attrs = list(vendor["attributes"])
    if legacy and not safe:
        attrs.extend(vendor["curve_attributes"])
    data[1, vendor["cluster"], 65531] = sorted(attrs) + list(GLOBALS)
    if not (legacy or safe):
        defaults = PROFILES["defaults"]
        attributes = {
            0: [dict(enumerate(row)) for row in PROFILES["catalog"]],
            1: [dict(enumerate(row)) for row in defaults["assignments"]],
            2: dict(enumerate(defaults["context"])),
            3: dict(enumerate(defaults["selected"])),
            4: None, 5: 1, 6: False, 7: 0,
            16: dict(enumerate(defaults["particle_response"])),
            32: defaults["rules"],
            33: dict(enumerate(defaults["startup"])),
            0xFFF8: [], 0xFFF9: PROFILES["accepted_commands"],
            0xFFFB: PROFILES["attributes"] + list(GLOBALS),
            0xFFFC: PROFILES["features"], 0xFFFD: PROFILES["revision"],
        }
        data.update({(1, OPRF, attr): value for attr, value in attributes.items()})
    return data


class DescriptorTests(unittest.TestCase):
    def test_production_roles(self):
        self.assertCountEqual(CONTRACT["profiles"], PRODUCTS)
        code = ['#include "purifier_endpoints.h"']
        for ep, spec in CONTRACT["endpoints"].items():
            role = spec["role"]
            code.append(f'_Static_assert(PURIFIER_EP_{role.upper()} == {ep}, "{role}");')
        subprocess.run(["cc", "-std=c11", "-Imain", "-fsyntax-only", "-x", "c", "-"],
                       input="\n".join(code), cwd=ROOT, text=True, check=True)

    def test_capture_integrity(self):
        header = "PROFILE mb3"
        attr = "ATTR 0 0x1d 3 [1, 2, 3]"
        self.assertEqual(list(snapshots([header, attr, "TOPO_END"], "mb3")),
                         [{(0, DESCRIPTOR, 3): [1, 2, 3]}])
        for lines in (["PROFILE mb5"], [header, attr], [header, attr, attr, "TOPO_END"],
                      [header, "TOPO_ERR 0 29 3", "TOPO_END"]):
            with self.assertRaises(ValueError):
                list(snapshots(lines, "mb3"))

    def test_legacy_and_current(self):
        for particles in ("none", "pm1", "pm10", "both"):
            for safe in (False, True):
                data = fresh_flash(particles=particles, safe=safe)
                self.assertEqual(verify(data, safe=safe, particles=particles), [0, 1, 2, 3])
                legacy = fresh_flash(legacy=True, particles=particles, safe=safe)
                verify(legacy, legacy=True, safe=safe, particles=particles)
                if not safe:
                    with self.assertRaises(ValueError):
                        verify(legacy, particles=particles)
        internal = fresh_flash(legacy=True, internal=True)
        self.assertEqual(verify(internal, legacy=True, include_internal=True), list(range(11)))
        with self.assertRaises(ValueError):
            verify(internal, include_internal=True)

    def test_layout_selection_is_independent_of_version(self):
        for contract in (CONTRACT, LEGACY):
            self.assertEqual(version(contract), "0.9.4/9004")

        def check(data, *args):
            lines = ["PROFILE mb3", "ATTR 0 0x28 10 '0.9.4'", "ATTR 0 0x28 9 9004"]
            for (ep, cluster, attr), value in data.items():
                lines.append(f"ATTR {ep} {cluster:#x} {attr} {value!r}")
            capture = "\n".join([*lines, "TOPO_END"])
            with patch.object(Path, "read_text", return_value=capture), \
                    redirect_stdout(StringIO()), redirect_stderr(StringIO()):
                main(["--profile", "mb3", *args, "capture.log"])

        current, selectors = fresh_flash(), fresh_flash(legacy=True)
        check(current)  # Operating Profiles is the default even when the version is explicit.
        check(current, "--version", "0.9.4/9004")
        check(selectors, "--layout", "selectors")
        check(fresh_flash(legacy=True, internal=True), "--layout", "selectors", "--include-internal")
        with self.assertRaises(SystemExit):
            check(current, "--layout", "selectors")
        with self.assertRaises(SystemExit):
            check(selectors, "--version", "0.9.4/9004")
        with self.assertRaises(SystemExit):
            check(current, "--version", "0.9.3/9003")
        # In safe mode the two devices expose the very same paths.
        self.assertEqual(fresh_flash(safe=True), fresh_flash(legacy=True, safe=True))

    def test_reject_descriptor_drift(self):
        data = fresh_flash()
        vendor = CONTRACT["vendor"]
        vendor_attrs = (1, vendor["cluster"], 65531)
        extra_attr = max(vendor["attributes"]) + 1
        for key, value in [((0, DESCRIPTOR, 3), [1, 2]), ((2, DESCRIPTOR, 0), [[0x0302, 1]]),
                           ((2, DESCRIPTOR, 1), [29, 3, 91, 1066]), ((1, DESCRIPTOR, 2), []),
                           ((1, DESCRIPTOR, 1), CONTRACT["shapes"]["control"]["servers"]),
                           ((2, 0x042A, 8), 0), (vendor_attrs, data[vendor_attrs] + [extra_attr])]:
            with self.subTest(path=key), self.assertRaises(ValueError):
                verify({**data, key: value})
        unexpected = max(map(int, CONTRACT["endpoints"])) + 1
        with self.assertRaises(ValueError):
            verify({**data, (unexpected, DESCRIPTOR, 1): []})
        for option in (dict(safe=True), dict(include_internal=True), dict(particles="both")):
            with self.assertRaises(ValueError):
                verify(data, **option)
        with self.assertRaises(ValueError):
            verify({**fresh_flash(safe=True), (1, OPRF, 5): 1}, safe=True)

    def test_operating_profiles(self):
        data = fresh_flash()
        catalog = data[1, OPRF, 0]
        for attr, value in [(0, [{**catalog[0], 3: [5]}, *catalog[1:]]),
                            (1, [{0: 0, 1: 0}, {0: 1, 1: 2}, {0: 2, 1: 1}]),
                            (2, {0: 0, 1: 0}), (3, {0: 0, 1: 0, 2: 1}), (4, {0: 0, 1: 0}),
                            (5, 4), (5, 7), (6, 1), (7, 4), (16, {0: 4, 1: 4}),
                            (32, [0]), (33, {0: 255, 1: 255}), (0xFFF8, [0]), (0xFFF9, [0]),
                            (0xFFFB, []), (0xFFFC, 0x01), (0xFFFD, 2)]:
            with self.subTest(attribute=attr, value=value), self.assertRaises(ValueError):
                verify({**data, (1, OPRF, attr): value})
        data[1, OPRF, 5] = 4
        data[1, OPRF, 4] = {0: 2, 1: 17}
        verify(data)  # independently confirmed Sleep while Home is selected
        for attr in PROFILES["attributes"] + list(GLOBALS):
            with self.subTest(missing=attr), self.assertRaises(ValueError):
                verify({key: value for key, value in data.items() if key != (1, OPRF, attr)})
