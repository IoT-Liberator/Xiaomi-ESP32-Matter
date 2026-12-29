# Binding external sensors

Endpoint 1 hosts the Binding server and the six clients listed below.
[Client registration and subscription ownership](../main/matter_binding.cpp),
[path selection and TLV decoding](../main/binding_attributes.h) and
[source identity, normalization and lifetime](../main/binding_sources.h)
run on the CHIP task. The [UART bridge](../main/air_bridge.h) receives a
local slot, a display name and independent observations. It never needs a
fabric or node identifier.

## Configuration and scope

1. On each fabric separately, commission both the purifier and the sensor.
   On the sensor, grant **View** over CASE to the purifier's operational
   node ID on that fabric for the chosen measurement clusters. Allow the
   metadata paths below for labels and power detection. Preserve existing
   ACL entries, particularly administrator access.
2. Read Descriptor's DeviceTypeList, ServerList and PartsList to locate the
   actual measurement endpoints. An aggregator can have several children
   of the same type. A PartsList establishes topology, not a common physical
   sensor. Bind each endpoint explicitly. Do not copy the node ID used in
   one fabric into another fabric's binding list.
3. As an administrator, read the current Binding list on endpoint 1 and
   retain the entries you need when writing that fabric's replacement list.
   For example, the following binds purifier 0x1234 to PM2.5 on node
   0xBEEF endpoint 2 and to PM2.5 and PM10 on node 0xCAFE endpoint 3.

```sh
chip-tool descriptor read parts-list 0xCAFE 0
chip-tool descriptor read device-type-list 0xCAFE 3
chip-tool descriptor read server-list 0xCAFE 3
chip-tool binding read binding 0x1234 1
chip-tool binding write binding '[{"fabricIndex":1,"node":48879,"endpoint":2,"cluster":1066},{"fabricIndex":1,"node":51966,"endpoint":3,"cluster":1066},{"fabricIndex":1,"node":51966,"endpoint":3,"cluster":1069}]' 0x1234 1
```

With Cooperative Auto, omitting `cluster` explicitly grants that endpoint's
six supported measurements, subject to the remote ACL. This can save binding
table space. Prefer narrow cluster entries on devices with small subscription
path pools. A confirmed local-only MCU stops all sensor subscriptions. A transient
UART renegotiation keeps the cooperative subscriptions and their original
timestamps.

The first eight distinct eligible (fabric index, node ID, endpoint) tuples
in table order receive slots. Additional cluster entries for those tuples
still contribute. Group, self, invalid, foreign-fabric and unrelated cluster
entries contribute nothing. A ninth distinct tuple waits until space opens.
There is no merge across endpoints, labels or fabrics. One physical device
bound through two fabrics therefore occupies two slots and may have two
names. Revoking one leaves the other grant independent. Bind it once if a
single OLED entry is desired. Removing a peer and binding its replacement
is the reliable identity boundary when an administrator reuses a node ID.

For example, the [reported ALPSTUGA descriptor](https://www.matter-survey.org/device/alpstuga-air-quality-monitor-4476-12289)
places PM2.5, temperature and relative humidity on endpoint 1. This
purifier publishes those clusters on endpoint 2. On either device the
three paths use one source slot and one subscription. Discover the actual
endpoint on the installed firmware. A controller's service tiles do not
establish the Matter endpoint layout. CO₂ is never requested, including
with an endpoint-wide grant.

## Measurement paths

The paths use the generated clusters and attribute IDs in the
[pinned SDK](../sdk-versions.json). All six MeasuredValue attributes have
ID 0 and are nullable. Concentrations require MeasurementUnit (ID 8).
Each accepted value rounds to the nearest wire unit, with ties away from
zero. A null has no numeric payload.

| Channel | Cluster | Attribute input | UART unit |
| --- | --- | --- | --- |
| PM2.5 | 0x042A | float, unit 4 | µg/m³ |
| PM1 | 0x042C | float, unit 4 | µg/m³ |
| PM10 | 0x042D | float, unit 4 | µg/m³ |
| TVOC | 0x042E | float, unit 1 | ppb |
| Temperature | 0x0402 | signed 16-bit hundredths °C | tenths °C, details only |
| Relative humidity | 0x0405 | unsigned 16-bit hundredths % | tenths %, details only |

Malformed values, non-finite concentrations, negative concentrations,
concentrations above 65535, temperatures below absolute zero, humidity
above 100% and incompatible units are invalid. Unit loss invalidates a
channel. Correcting a unit alone cannot resurrect its previous reading.
CO₂ and VOC indices have no path.

## Names and privacy

Bridged Device Basic Information NodeLabel at the exact bound endpoint takes
precedence over Basic Information NodeLabel at endpoint 0. Both are optional
in practice because a remote ACL can deny them. FixedLabel and UserLabel are
lists of arbitrary key/value pairs without a standardized display-name key.
A name stored exclusively by a controller such as Apple Home or Home
Assistant is unavailable. The unnamed fallback has zero bytes. The UART
encoder validates and bounds UTF-8 at 24 bytes. A rename affects registration
only. Readings, labels and effective values are private to the local pair.

## Event-driven acquisition

Each selected endpoint owns one automatically resubscribing ReadClient.
Starts are staggered by the existing snapshot loop. That loop never polls a
sensor for values. The client requests the following reporting windows.

| Power evidence | Minimum event interval | Maximum interval (heartbeat) | Observation lifetime |
| --- | --- | --- | --- |
| Wired | 5 s | 60 s | 66,000 ms |
| Battery, ICD or unknown | 30 s | 300 s | 330,000 ms |

The purifier itself reports its single AC mains supply through the standard
[Power Source server](../main/matter_power_source.h) on endpoint 0. The
wired feature, active status, order 0, description, AC current type and empty
node-wide endpoint list are fixed. To verify a peer, use
`chip-tool power-source read feature-map 0xCAFE 0` and expect bit 0.
The sensor ACL must allow the purifier to read this metadata.

The first subscription uses the conservative window. The priming report
includes Power Source FeatureMap on the bound endpoint and root, plus ICD
Management OperatingMode on the root. The fast window requires confirmed absence
of ICD Management and no indication of battery power on either endpoint.
Only UnsupportedCluster establishes absence. An optional OperatingMode
or bridged NodeLabel can be missing on a device with that cluster.

* Wired power on the bound endpoint is sufficient even with unknown root
  power or bridge metadata.
* To rely on wired power at the root, the bound endpoint must lack both
  Power Source and Bridged Device Basic Information. Missing or denied
  metadata cannot establish either absence. A power source elsewhere on
  the node is insufficient.

Changing policy requires a new subscription because its intervals are
fixed at establishment. A server may
choose a different reporting interval. The requested heartbeat plus 10%
remains the local expiry limit.

CHIP's NotifySubscriptionStillActive can occur on empty reports and on
chunks. It never changes a timestamp. At a completed report, the client
checks each channel separately. The last 10% of a heartbeat is the window
for an early confirmation. An unrelated update before this window can
delay the next opportunity. For example, a wired peer that reports a
different channel at 50 s may send nothing else until 110 s. The first
channel expires at 66 s, even though the subscription is healthy. This
deliberately allows a gap instead of waking a silent peer. When a channel is due, one
unfiltered Read on the existing CASE session can confirm all measurements
while the peer is active. Requests are at least 54 s apart for wired and
270 s apart for battery or unknown sources. There is no timer-driven Read
or new CASE setup for this confirmation.
No response means no extension. This confirms the server's currently
exposed attributes, without claiming a new physical acquisition. The
request time bounds the lifetime of a confirmation. A newer subscription
update takes precedence over an overlapping Read value for the same
field. Root power, endpoint power, ICD and bridge evidence are reconciled
independently. A new endpoint label cannot mask battery evidence in the
Read. An explicit access denial takes priority over either value. The version of a repeated
subscription value suppresses duplicates within that channel. A new
version can carry the same number.

The priming report is held until subscription establishment. A changed
binding list triggers reconciliation via kBindingsChangedViaCluster, with
a second table lookup before accepting reports and commands and at each
snapshot. A fabric delegate cancels ownership before fabric removal or on
credential update. Both events and any local ACL edit also cancel queued
display requests and unsent opt-ins. An accepted opt-out remains in force.
Path-level access failures remove the affected grants and preserve other
channels' original clocks within an active subscription.
An inactive subscription revokes the slot, clears unit state and disarms
any outstanding confirmation. The CHIP task destroys clients outside
callbacks. CASE and the publisher enforce the remote ACL. A remote policy
change cannot be observed before the peer sends a status, a new interaction
reveals it, or the corresponding data or subscription expires.

## Physical sample identity

Matter DataVersion is per cluster. A single ReportData message can contain
values acquired at different times. Neither matching versions, adjacent
callbacks nor a common endpoint proves physical simultaneity. Standard
Matter values therefore produce separate observations even when PM2.5 and
PM10 arrive in one report. Keep each channel's sequence and expiry.

[Auto policy revision 2](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/f340234a06f30b2acc37f9dd8f4dfa41ebaeb35f/docs/EXTERNAL_AIR.md)
allows the MCU to derive a coarse index from separate 91:52 observations
with the same source ID while both values remain valid. Updating either
value recomputes the index without extending the other value's lifetime.
A null, invalidation, withdrawal or expiry of either value immediately
removes that contribution. Different source IDs never combine, including
two endpoints on the same node. The radio never transmits a coarse index
or forwards another source's effective readings.

The earlier policy used by the [simulation fixture](../sim/cooperative/README.md)
requires one joint observation. Its dedicated paired encoder assumes a
producer that can establish a shared physical sample. Standard Matter
reports continue to use independent observations under both policies.

## Reproduction

Run `bash tools/run-binding-tests.sh --sanitize`. The host harness exercises
the production callback code using a scripted SDK surface. It does not open
a fabric or validate CASE, packet delivery, negotiated timing or power draw.
Those require a real Matter publisher and qualification of the installed
ACL, descriptor layout and measured report timing.
