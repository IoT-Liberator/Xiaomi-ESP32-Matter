# Purifier Matter endpoint contract

The current layout applies to 3H (mb3), Elite (meb1), 4 (mb5), 4 Pro
(vb4) and Smartmi (za1). An endpoint ID identifies the same function
across models, sensor discovery, restarts and safe mode in this build.
Before 1.0, unused endpoint and vendor IDs are available for reuse.
Discover the current layout from Descriptor after an upgrade.

## Registry and visibility

The [firmware registry](../main/purifier_endpoints.h) names the addresses.
The [Operating Profiles fixture](../tests/fixtures/purifier_endpoints_9004.json) describes
the current roles, device types, revisions and cluster lists.
The [selector fixture](../tests/fixtures/purifier_endpoints_9004_selectors.json)
describes the experimental layout. Fixture IDs are decimal.

Both images report 0.9.4 (9004). In normal mode, look for server cluster
`0xFFF2FC01` on EP1 to identify Operating Profiles. The experimental
image exposes separate selectors instead. Safe mode hides both features,
so its Descriptor alone cannot identify the layout. Use the build manifest
or repeat discovery after leaving safe mode.

| EP | Role | Normal operation | AutoCurve safe mode |
| ---: | --- | --- | --- |
| 0 | Root Node and OTA Requestor | Visible | Visible |
| 1 | Air Purifier, Binding and vendor controls | Includes Operating Profiles | Operating Profiles omitted |
| 2 | Air Quality Sensor with local temperature, relative humidity and PM2.5 servers | Visible | Visible |
| 3 | Electrical Sensor | Visible | Visible |

Root Descriptor PartsList contains 1, 2 and 3. Discover Operating Profiles
through ServerList on EP1. Its absence also covers an extension-disabled
build. A legacy MCU can store preferences through the ESP32 even when
it cannot apply them. Inspect ApplicationState to distinguish these cases.

PM1 and PM10 independently add server clusters to EP2 when available.
The [six external measurement clients](BINDING_SOURCES.md) live on EP1.
A TVOC client does not imply a local TVOC concentration measurement.
The [Matter feature guide](MATTER_FEATURES.md#standard-clusters) explains
the local sensor types and units. A controller chooses how to group them
in its UI. Read Descriptor to determine the paths.

## Migrating from 0.9.4 to Operating Profiles

The [revision 1 contract](OPERATING_PROFILES.md) replaces the experimental
9004 selectors while retaining EP0–3. Follow the [LAN reinstallation guide](OTA.md#reinstalling-an-experimental-094-build)
when both images report 9004.

| Experimental selector path | New path on EP1, cluster `0xFFF2FC01` |
| --- | --- |
| EP4 and EP8 Mode Select | SetProfile for Home and Away with Auto IDs 0–3 |
| EP5 Mode Select | SetProfile for Sleep with public IDs 16–18, replacing 0–2 |
| EP6 and EP7 internal contexts | SetContext and SetStartUpContext |
| EP9 and EP10 Mode Select | SetParticleResponse with both values in real units instead of indices |
| EP1 `0xFFF2FC00` attributes 36–39 | SelectedProfile, ActiveProfile, ApplicationState, Pending and ApplicationError |
| EP1 `0xFFF2FC00` attributes 40–43 | ContextRules and SetContextRule |

The existing two binary records retain settings. No migration of controller
automations, scenes, groups, bindings, ACL targets or subscriptions occurs.
Rediscover each affected node and revise paths by purpose on every fabric.
An ACL granting Manage across EP1 can now include profile configuration.
No fabric reset is part of this change.

## Migrating from 0.9.3 to 0.9.4

The earlier 0.9.3 (9003) source at `07852da` allocated separate climate
endpoints. Grouping their servers on EP2 shifted subsequent allocations
in the experimental 0.9.4 (9004) selector build. This table describes that one transition.

| Function | 9003 EP | Experimental 9004 selector EP |
| --- | ---: | ---: |
| Root, purifier and air quality | 0, 1, 2 | 0, 1, 2 |
| Temperature | 3 | 2 |
| Relative humidity | 4 | 2 |
| Electrical | 5 | 3 |
| Home and Sleep selectors | 6, 7 | 4, 5 |
| Hidden Away and Night switches | 8, 9 | 6, 7 |
| Away selector | 10 | 8 |
| Gamma and offset selectors | 11, 12 | 9, 10 |

**On the experimental selector build, an old EP10 Away command can silently change the custom offset.**
Both roles use Mode Select (0x0050) and accept ChangeToMode. A successful
write alone cannot confirm the intended role. An endpoint-scoped ACL
may also grant access to a different function after the upgrade.

Before resuming automations, rediscover the node on each fabric. Compare
PartsList, DeviceTypeList, ServerList and ClientList with the registry.
Confirm selector descriptions and tags before writing. Review cached
automation and scene paths, subscriptions, ACL targets and binding entries
on every affected peer. Update each by function. The firmware does not
rewrite controller or peer configuration. See also the
[profile storage changes](COOPERATIVE_AUTO.md#development-firmware-changes).

In a previous deployment, Apple Home regrouped relative humidity on three
purifiers without a reset. That observation provides no guarantee about
refresh timing or repair of stored paths.

## Reproducing the regression

From the repository root, run `python3 -B -m unittest discover -s sim/purifiers -v`.
The [host tests](../sim/purifiers/test_descriptors.py) compare the firmware
registry against the independent Operating Profiles fixture.
They also exercise the verifier with intentionally changed descriptors.
The [AutoCurve composition tests](../tests/autocurve_composition_test.py)
check both 9004 layouts separately.

Follow the [esp-emu probe instructions](../sim/purifiers/descriptor_probe/README.md)
to compare the running CHIP data model on all five profiles with the same
fixture. Inspect normal and safe mode and exercise PM1, PM10 and H44 rediscovery.
Use `--layout selectors` for archived selector captures. Only that layout accepts the internal-switch option. The
[verifier](../sim/purifiers/check_descriptors.py) checks each snapshot
including root membership, cluster direction, role and software version.
Use the normal signed image for [size measurements](COOPERATIVE_RESOURCES.md).
These local tests do not commission a node or exercise a controller's cache,
live ACL decisions or physical hardware.
