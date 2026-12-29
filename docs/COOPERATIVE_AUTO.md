# Cooperative Auto

The [Binding client](BINDING_SOURCES.md) supplies observations to one
purifier controller. The controller alone filters readings, selects a
winner, runs AutoCurve and protects the motor. No cloud service, permanent
controller or elected master participates in that decision. The five
OLED profiles are mb3, meb1, mb5, vb4 and za1. The numeric 3C and 4 Lite
protocols do not implement this extension.

## Where the code lives

| Responsibility | Entry point |
| --- | --- |
| Client clusters, Binding table and subscription lifetime | [matter_binding.cpp](../main/matter_binding.cpp) |
| CASE paths, TLV types, units and naming | [binding_attributes.h](../main/binding_attributes.h) |
| Fabric-scoped identity, power, expiry and confirmation | [binding_sources.h](../main/binding_sources.h) |
| AC supply on endpoint 0 | [matter_power_source.h](../main/matter_power_source.h) |
| Local publication and loop prevention | [matter_runtime.cpp](../main/matter_runtime.cpp) publishes local concentrations. [matter_vendor.cpp](../main/matter_vendor.cpp) exposes no remote measurement. |
| Manual control, opt-in and scheduling | [purifier_automation.cpp](../main/purifier_automation.cpp) |
| Authorized mobile actions | [matter_air.cpp](../main/matter_air.cpp) and [air_action.h](../main/air_action.h) |
| Serialized boundary and poll arbitration | [air_bridge.h](../main/air_bridge.h), [miot_uart.c](../main/miot_uart.c) and [miot_protocol.c](../main/miot_protocol.c) |
| Registration, revocation, per-channel clocks and sequences | [air_sources.c](../main/air_sources.c) |
| Session negotiation, policy and lost acknowledgements | [air_session.c](../main/air_session.c) |
| Wire format and private page decoding | [air_wire.c](../main/air_wire.c) |

## Controller contract

The [controller contract for Auto policy revision 2](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/f340234a06f30b2acc37f9dd8f4dfa41ebaeb35f/docs/EXTERNAL_AIR.md)
preserves the [17 v1 exchange vectors](../tests/EXTERNAL_AIR_V1.tsv).
The [simulation pin](../sim/cooperative/mcu-revision.txt) exercises the earlier
policy. Both use the same 91:50 transport profile. A separate controller
property, 91:60, reports policy revision 2. This radio does not query it
and uses the installed controller's policy. A companion requiring revision 2
must verify the revision before enabling participation. A controller
without bit 256 remains in local control.

1. The existing extension probe reads 91:1. Cooperative Auto requires
   version 1 and bit 256 of 91:2. Ignore unknown bits. Bit 128 enables
   separate diagnostics and grants no control rights.
2. Read 91:50 with get_properties and require exactly
   `"010818303c3f01"`. Only then use air_get or air_set. Private calls
   never pass through the value cache, LAN, Cloud, debug RPC or arbitrary
   property encoding. This firmware has no raw UART command tunnel.
3. Read 91:58 directly. Open a strictly newer session at transaction 1
   using 91:53. Confirm the open flag and prefix before use. The MCU
   starts with participation disabled. Register endpoints with 91:51,
   send the initial fresh observations with 91:52 and apply an explicit
   opt-in with 91:57. A label change only updates registration.
4. Allocate opaque IDs from 1. A full revocation retires the ID, cancels
   unsent samples and takes priority over new registrations. A partial
   revocation re-registers the remaining grants under a new ID with the
   original sequences and deadlines. Removing the last valid measurement
   cannot give it a longer life. A command already sent can take effect
   before the removal reaches the MCU. On an interrupted link the MCU
   enforces local expiry.
5. The existing get_down scheduler sends at most one RPC every 500 ms.
   With both queues ready they alternate. Network progress, recovery,
   maintenance and lifecycle admission remain with their current owners.
   The queue coalesces updates per channel and visits dirty channels in
   round-robin order. It subtracts acquisition-to-poll time before encoding.
   A burst can outpace UART. Intermediate samples can be replaced and
   expired samples are discarded. No cache hit or retry advances a clock.
6. Permit one in-flight request. SET acknowledgements identify the
   property and status only. After an ambiguous SET, read 91:58 before
   further private writes. If the commit matches, continue without
   replay. Otherwise open a new session and rebuild from still-authorized
   unexpired observations. No duplicate restarts an OLED presentation.
   IDs and transactions never wrap within a session. Exhausting the
   session number stops cooperation. Source sequences wrap modulo 65536.
   A SET reply alone cannot distinguish arbitrary same-property reordering
   across a broken serial link. Opening a session always requires readback.

Only direct reads are useful for 91:54–56. The private page decoder
checks the caller's expected session and transaction, sizes, state and
UTF-8. The controller test harness exercises the 91:53 cursor. The
shipping client has no UI polling loop and offers no page-read command.
On the controller, 91:55 identifies the winning source for a selected
pollutant. The 91:56 page identifies the controlling Auto demand by source
ID, channel and requested RPM before the ramp. The two winners can differ.
Neither page is exposed through Matter or LAN.

## Physical readings

Endpoint 2 continues to publish the purifier's own PM and Air Quality.
Local temperature and humidity share endpoint 2. A local
particle fault is still visible. No aggregate is written to the attribute
store. Vendor attribute 13 is absent to prevent cross-fabric disclosure. Names and effective values stay on the local pair.

H42 qualifies PM1 and PM10. H43 supplies PM2.5 only. H44 has two
[controller layouts](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/47e4d0fe0350a8f796d50796faf13a46ae58bc3f/docs/DRIVER_PMS.md#h44-secondary-channel).
Their existing numeric compatibility fields 91:10 and 91:11 remain on
the local measurement endpoint. Their mass interpretation is provisional.
91:15 stays local. The ESP32 neither reconstructs layout 0's index nor
publishes an index cluster.

The radio sends separate 91:52 observations for PM2.5 and PM10 even
when they arrive together. With [policy revision 2](BINDING_SOURCES.md#physical-sample-identity),
the MCU computes a coarse index from the same source ID while both readings
are valid. For example, PM2.5 of 20 and PM10 of 80 produce 39. A PM2.5
reading of 34 from another ID can win the PM2.5 comparison without
changing that index. PM1 and standalone PM10 cannot set fan speed.

Revision 2 also admits external TVOC in ppb for Auto by default. Local
native ppb (91:16) and an estimate available only in its absence (91:17)
have different provenance. The radio publishes neither as a local Matter
TVOC measurement. A gas demand on 91:56 may also reflect a local VOC
index and does not report a concentration.

## Mobile command v1

Send a timed CASE Invoke to endpoint 1, cluster `0xFFF2FC00`, command
`0x0A` (CooperativeAir). The ACL must grant Administer for this path.
Use an anonymous TLV structure with the following unsigned fields in
order. Additional fields are rejected. The protocol is a request with
an Interaction Model status response. A success acknowledges admission.
It cannot promise that the panel is on or that the page was visible.

| Tag | Type | Field |
| --- | --- | --- |
| 0 | uint8 | Required action from the table below |
| 1 | uint64 | Only for action 3, peer node on the caller's fabric |
| 2 | uint16 | Only for action 3, bound remote endpoint |

| Action | User intent | MCU request |
| --- | --- | --- |
| 0 | Cancel the presentation | 91:59, 00 |
| 1 | Compare all sources on the panel | 91:59, 01 |
| 2 | Cycle through details | 91:59, 02 |
| 3 | Show the selected device for five seconds | 91:59, 03 plus locally resolved ID |
| 4 | Use only the local sensor in Auto | 91:57, 00 |
| 5 | Allow external participation in Auto | 91:57, 01 |

For example, show node 48879 endpoint 2 using fields `{0:3, 1:48879, 2:2}`.
The sender cannot supply a fabric index, MCU ID or UART line. A lookup
outside its own fabric fails. Compare and details affect only the physical
panel. No list, label, reading or result page is returned. The MCU handles
paging, protection and timeouts. One command suffices. A local ACL change,
fabric removal or credential update cancels queued display requests and
unsent opt-ins.
An accepted opt-out stands even if an earlier enable acknowledgement
arrives late. At dispatch, a selected ID must still belong to the same
live source.

Wrong field types or combinations yield InvalidCommand. Missing CASE or
privilege yields UnsupportedAccess. An untimed request yields
NeedsTimedInteraction. A companion without an open session yields
InvalidInState. An unavailable source or busy presentation returns Failure.

### Mode Select and schedules

Mode Select and schedules keep their published IDs and existing ACLs.
Mode 4 or an enabled mode-4 schedule on v1 expresses participation only.
It cannot turn the device on, force Auto over a local choice, write an RPM
or request Favorite. The real mode remains visible. A successful manual Mode Select still
holds the schedule for 30 minutes. Receiving a measurement never extends
that hold. An explicit Mode Select 0 selects local Auto. A vendor action 4 changes only participation.
Off, Sleep, Favorite and manual control still belong to the controller.
Attribute 14 reports participation after acknowledgement. Radio policy
lives in RAM and an ESP32 reboot requires a new opt-in. A link re-probe
can restore a previously admitted choice after the new session opens.

### Development firmware changes

The ESP32 no longer maps external PM2.5 to a Favorite speed. A controller
without v1 retains its local Auto operation and cannot enable participation.
The radio cancels sensor subscriptions when it identifies a local-only
controller.

The [endpoint contract and migration table](MATTER_ENDPOINTS.md#migrating-from-093-to-094)
cover migration from 9003 and from experimental 9004 selectors to Operating Profiles.
Review automations, subscriptions, ACLs and bindings before use. An old EP10 Away
command can change the offset on the experimental selector build. The current
9004 image has no EP10.

[AutoCurve storage](AUTO_CURVE.md#the-persistent-state) now uses binary
records. A unit containing only old text profiles starts with defaults.
Reapply any custom profiles, contexts, startup policies and context rules
when qualifying these development images. No factory reset is required.
The change does not migrate or erase any Matter fabrics or Xiaomi settings.

## Validation and qualification

| Layer | Reproduction and limits |
| --- | --- |
| Host | [Host checks](VALIDATION.md) include [report callbacks](../tests/binding_client_test.cpp), [app actions](../tests/air_action_test.cpp), [wire vectors](../tests/air_session_test.c), [the UART scheduler](../tests/miot_ext_test.c) and LAN/Cloud dispatcher tests. The scripted callbacks do not establish CASE. |
| Controller | [CortexSim](../sim/cooperative/README.md) runs packed controller firmware on all five boards. It also pairs the real ESP32 C scheduler on a host with separate 3H and 4 Pro controllers. |
| ESP32 | [Resource measurements](COOPERATIVE_RESOURCES.md) distinguish signed Xtensa builds, simulator telemetry and CHIP capacities. The normal stock-layout application remains the size criterion. |
| Network | A live controller, a publisher with a known power source and actual CASE traffic are required to establish interoperability, ICD wake cost and timing. |
| Physical | No qualification of motor ramps, display readability, watchdog behavior under physical load, commissioning or sleep current follows from a host test. |

### Software results and code review

* The sanitized callback and command harness exercised 100 reconnect cycles
  with a second fabric still present. It covered 96.81% of lines across
  the two Matter adapters and their three supporting headers. These
  callbacks exercise subscription ownership, authorization decisions
  and TLV field handling with scripted inputs.
* The 17 UART vectors matched the controller fixture exactly. The five
  controller images passed 40 controller scenarios in total and five
  additional paired host-radio cases. The [simulation report](../sim/cooperative/README.md)
  includes both expiry orders, the synthetic paired sample, bidirectional
  sharing and dispatch latencies. The [resource report](COOPERATIVE_RESOURCES.md)
  covers signed firmware, emulated processors and explicit limits.
* Independent first-time readers found all ten navigation targets through
  the Matter guide and the responsibility table above. Review identified
  opt-out during an outstanding enable, loss of a partially authorized
  channel and the disabled-extension build. The host tests exercise the
  first two and a separate build linked without the extension.
* The initial Cooperative Auto scan of 16 new or rewritten firmware files found no repeated
  block of eight consecutive non-comment code lines after trimming. The
  attribute callback handles endpoint metadata, power and measurement
  paths in report order. Value conversion and expiry live outside it.

### First installation test, 3H and IKEA ALPSTUGA

1. On the bench, record the exact ESP32 and MCU versions, H43 identity,
   working local input, Auto state and panel state. Check for bit 256 and
   the profile shown above. A legacy pairing cannot run the v1 test.
2. Commission both on the same fabric. Read the purifier's Descriptor
   DeviceTypeList and ServerList at endpoint 2. Expect type 0x002C and
   clusters 0x005B, 0x042A, 0x0402 and 0x0405 with H43. Inspect each
   measurement independently in Apple Home and compare with raw attribute
   reads. A controller can group or omit services in its UI. Follow the [ACL and discovery
   procedure](BINDING_SOURCES.md). Determine the actual PM2.5 endpoint,
   its unit and power evidence. Bind only the intended endpoint. Grant
   View to the purifier, not to an unrelated controller identity.
3. Observe CASE establishment and the initial attribute report. Check
   min/max requests of 5/60 s on confirmed mains or 30/300 s otherwise.
   At dispatch check that age plus remaining is 66,000 or 330,000 ms.
   With no opt-in the device stays local. Use action 5, then compare,
   details, show and cancel. Check the three-second winner name and
   return of the local climate values. Repeat with a renamed label.
4. Hold the value constant and check for at most a scoped confirmation
   on an active peer. Suppress readings and confirmation responses while
   preserving liveness. Check expiry from the original observation.
   Revoke View and remove the binding separately. Confirm local fallback.
   Restore access, rebind, then select local policy. Verify that enabling
   cooperation does not wake an off unit or displace Sleep.
5. Record minimum internal heap, largest free block, CHIP and UART stack
   margins, reconnect behavior and control latency during commissioning,
   Identify, disconnection, recovery and update progress. Redact network
   identifiers, source names, credentials and measurements from shared logs.

### Second installation test, 3H and 4 Pro with a shared ALPSTUGA

1. Qualify each local endpoint separately, including H44 compatibility
   readings. Bind each purifier to the other's physical PM endpoint and
   to ALPSTUGA. Verify View both ways. For multi-admin, give each link
   its own common fabric and repeat with equal node IDs on two fabrics.
2. Check both raw PM attributes while the common source wins on the
   panels. Remove that source first, then repeat with the peer removed
   first. No purifier may sustain the lost maximum through its neighbour.
   Turn one purifier off and confirm autonomous operation of the other.
3. On policy revision 2, send separate PM2.5 and PM10 reports for one
   source while both are fresh. Confirm the coarse contribution ends
   when either expires, even if the other keeps reporting. Repeat with
   different source IDs and confirm that they never combine. Compare
   demand before ramp limits. The pinned revision 1 simulation requires
   a joint observation instead.
4. Remove one fabric, reuse the peer's old node ID only after unbinding,
   and verify that stale callbacks and queued display requests cannot
   target the replacement. Verify that a different fabric cannot request
   a source by the first fabric's identity.
