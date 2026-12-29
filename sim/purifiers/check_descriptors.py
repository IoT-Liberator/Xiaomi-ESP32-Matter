"""Compare esp-emu's decoded Matter attributes with the purifier endpoint contracts."""

import argparse
import ast
import json
from pathlib import Path

FIXTURES = Path(__file__).resolve().parents[2] / "tests/fixtures"
CONTRACT = json.loads((FIXTURES / "purifier_endpoints_9004.json").read_text())
LEGACY = json.loads((FIXTURES / "purifier_endpoints_9004_selectors.json").read_text())
DESCRIPTOR = 0x001D
PROFILES = CONTRACT["operating_profiles"]
GLOBALS = (0xFFF8, 0xFFF9, 0xFFFB, 0xFFFC, 0xFFFD)


def version(contract):
    info = contract["baseline"]
    return f"{info['version']}/{info['number']}"


def snapshots(lines, profile):
    """Only decode the diagnostic probe's local, synthetic observations."""
    lines = iter(lines)
    if next(lines, "").strip() != f"PROFILE {profile}":
        raise ValueError("missing or wrong simulator profile")
    current = {}
    for line in lines:
        if line.startswith("TOPO_ERR"):
            raise ValueError("probe could not read an attribute")
        if line.startswith("ATTR "):
            _, ep, cluster, attribute, text = line.split(maxsplit=4)
            key = int(ep), int(cluster, 0), int(attribute)
            if key in current:
                raise ValueError(f"duplicate attribute {key}")
            current[key] = ast.literal_eval(text.strip())
        if line.strip() == "TOPO_END":
            yield current
            current = {}
    if current:
        raise ValueError("incomplete descriptor snapshot")


def expect(path, actual, expected):
    # Compare scalar types too. Python alone equates False with integer 0.
    if actual != expected or json.dumps(actual, sort_keys=True) != json.dumps(expected, sort_keys=True):
        raise ValueError(f"{path}: expected {expected}, got {actual}")


def structure(fields):
    """Convert the fixture's field order to context-tagged CHIP structures."""
    return dict(enumerate(fields))


def verify_profiles(data, ep, present):
    """Check all Operating Profiles metadata and the fresh-flash values."""
    cluster = PROFILES["cluster"]
    paths = [(endpoint, attr) for endpoint, server, attr in data if server == cluster]
    attributes = PROFILES["attributes"] + list(GLOBALS)
    expect("Operating Profiles paths", sorted(paths),
           [(ep, attr) for attr in attributes] if present else [])
    if not present:
        return

    def read(attr):
        return data[ep, cluster, attr]

    expect("AttributeList", sorted(read(0xFFFB)), attributes)
    expect("AcceptedCommandList", sorted(read(0xFFF9)), PROFILES["accepted_commands"])
    expect("GeneratedCommandList", read(0xFFF8), PROFILES["generated_commands"])
    expect("FeatureMap", read(0xFFFC), PROFILES["features"])
    expect("ClusterRevision", read(0xFFFD), PROFILES["revision"])
    defaults = PROFILES["defaults"]
    expect("SupportedProfiles", read(0), list(map(structure, PROFILES["catalog"])))
    assignments = list(map(structure, defaults["assignments"]))
    expect("ProfileAssignments", read(1), assignments)
    expect("Context", read(2), structure(defaults["context"]))
    expect("SelectedProfile", read(3), structure(defaults["selected"]))
    # The companion may be inactive or operating. Active is the only state
    # carrying a confirmed selection, which can differ from SelectedProfile.
    active, state = read(4), read(5)
    if type(state) is not int or state not in range(7):
        raise ValueError(f"ApplicationState {state!r}")
    if state == 4:
        if active not in assignments:
            raise ValueError(f"ActiveProfile {active!r}")
        expect("ActiveProfile", active, assignments[assignments.index(active)])
    else:
        expect("ActiveProfile", active, None)
    if type(read(6)) is not bool:
        raise ValueError("Pending must be a boolean")
    expect("ApplicationError", read(7), 0)
    expect("ParticleResponse", read(16), structure(defaults["particle_response"]))
    expect("ContextRules", read(32), defaults["rules"])
    expect("StartUpContext", read(33), structure(defaults["startup"]))


def verify(data, *, safe=False, include_internal=False, particles="none", legacy=False):
    if include_internal and not legacy:
        raise ValueError("internal switches require --layout selectors")
    visible = {"always"}
    if not safe:
        visible.add("normal")
        if include_internal:
            visible.add("internal")
    contract = LEGACY if legacy else CONTRACT
    shapes = contract["shapes"]
    endpoints = {int(ep): role for ep, role in contract["endpoints"].items()
                 if shapes[role["shape"]]["visibility"] in visible}
    expect("endpoints", sorted({key[0] for key in data}), sorted(endpoints))

    for ep, role in endpoints.items():
        name = f"EP{ep} {role['role']}"
        shape = shapes[role["shape"]]
        types = data[ep, DESCRIPTOR, 0]
        expect(f"{name} DeviceTypeList", [[t[0], t[1]] for t in types], shape["types"])
        servers = list(shape["servers"])
        if role["shape"] == "control":
            if not safe and not legacy:
                servers.append(PROFILES["cluster"])
            verify_profiles(data, ep, not safe and not legacy)
        for particle, cluster in shape.get("optional", {}).items():
            if particles in (particle, "both"):
                servers.append(cluster)
        parts = sorted(set(endpoints) - {0}) if ep == 0 else []
        for attr, label, expected in ((1, "ServerList", servers),
                                      (2, "ClientList", shape.get("clients", [])),
                                      (3, "PartsList", parts)):
            expect(f"{name} {label}", sorted(data[ep, DESCRIPTOR, attr]), sorted(expected))
        if "description" in role:
            expect(f"{name} Mode Select", data[ep, 0x0050, 0], role["description"])
        if "tag" in role:
            tags = data[ep, DESCRIPTOR, 4]
            expect(f"{name} TagList", [[t[0], t[1], t[2], t[3]] for t in tags],
                   [[None, *role["tag"]]])
        if role["shape"] == "control":
            vendor = contract["vendor"]
            cluster = vendor["cluster"]
            expect("vendor commands", sorted(data[ep, cluster, 65529]), vendor["accepted_commands"])
            attrs = list(vendor["attributes"])
            if not safe:
                attrs.extend(vendor.get("curve_attributes", []))
            expect("vendor attributes", sorted(data[ep, cluster, 65531]), sorted(attrs) + list(GLOBALS))
        if role["shape"] == "air":
            for cluster in servers:
                if cluster not in (DESCRIPTOR, 3) and (ep, cluster, 0) not in data:
                    raise ValueError(f"{name} missing measurement on {cluster:#x}")
                if cluster in (0x042A, 0x042C, 0x042D):
                    expect(f"{name} {cluster:#x} unit", data[ep, cluster, 8], 4)
    return sorted(endpoints)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--profile", required=True, choices=CONTRACT["profiles"])
    parser.add_argument("--layout", choices=("profiles", "selectors"), default="profiles",
                        help="expected layout, independent of software version (default %(default)s)")
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--safe", action="store_true")
    modes.add_argument("--include-internal", action="store_true", help="archived selector diagnostics only")
    parser.add_argument("--particles", choices=("none", "pm1", "pm10", "both"), default="none")
    parser.add_argument("--version", default=version(CONTRACT),
                        help="expected SoftwareVersionString/SoftwareVersion (default %(default)s)")
    parser.add_argument("log", type=Path)
    args = parser.parse_args(argv)
    try:
        samples = list(snapshots(args.log.read_text().splitlines(), args.profile))
        if not samples:
            raise ValueError("no completed descriptor snapshot")
        # A clean-flash sensor discovery run starts without the optional PM paths.
        for index, sample in enumerate(samples):
            particles = args.particles if index == len(samples) - 1 else "none"
            visible = verify(sample, safe=args.safe, include_internal=args.include_internal,
                             particles=particles, legacy=args.layout == "selectors")
            observed = f"{sample[0, 0x0028, 10]}/{sample[0, 0x0028, 9]}"
            expect("software version", observed, args.version)
    except (ValueError, KeyError, TypeError, SyntaxError) as error:
        parser.error(f"{args.profile} descriptor mismatch: {error}")
    print(f"PASS {args.profile} {args.version} {args.layout} {args.particles} endpoints {visible}")


if __name__ == "__main__":
    main()
