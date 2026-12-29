# Operating Profiles

**IoT Liberator · Adopted contract 02 · Cluster revision 1**

The five purifier profiles implement this contract. The fan and humidity mappings are design targets.
Independent manufacturer extension. The humidity mapping refers to a development snapshot of Matter 1.7. This document does not establish CSA approval, release support or appliance compatibility.

## 1. Purpose

An automation should be able to request quiet operation for the bedroom without knowing a purifier's response curve, a fan's speed scale or a humidifier's target humidity. A controller that only understands standard Matter clusters must retain ordinary control of each appliance.

A **scenario** identifies when a preference applies. A **profile** identifies the behavior to use. The **context** selects a scenario. A device can remember Night during Away, accept an ordinary manual command and report exactly which policy is currently in force.

| Property | Definition |
|---|---|
| Classification | Application, base cluster, server, endpoint scope |
| Development ID | `0xFFF2FC01` under the existing test vendor. Production ID unassigned |
| Revision | 1. Adopted from design draft 02 |
| Placement | One instance on the functional endpoint. EP1 on the purifier and on the two standalone examples |
| State scope | One physical appliance configuration shared across fabrics |
| Interaction | Read, Subscribe and unicast Invoke. Standard globals. No cluster-specific events |
| Local test prefix | OPRF.S |

**Design decision.** Use the same cluster ID across products. Keep profile discovery, context resolution and readback common. Let each appliance own the regulated variable, actuator and interlocks. A generic numeric response curve would conflate three different operations. The first implementation only defines curve editing for the existing PM2.5 algorithm.

## 2. Device mappings

| Host | Standard authority | What a profile may add | What stays outside the profile |
|---|---|---|---|
| Air Purifier `0x002D` | On/Off, Fan Control and existing purifier mode control | Auto response and Sleep limits | Sensor calibration, fan power, Cooperative Auto participation |
| Fan `0x002B` | Fan Control `0x0202` and power control where present | A device-supported quiet or circulation policy | A private copy of speed, oscillation, direction or wind effects |
| Humidity Conditioner `0x007D` | On/Off and Humidistat `0x0205` | Context-dependent choice of quiet or ordinary operation | A second humidity target, mist type, mode, tank level or humidity measurement |

An endpoint with no distinct policy that its appliance can apply and confirm SHOULD omit Operating Profiles. A controller SHALL discover each endpoint independently. Optional elements are identified through FeatureMap and the relevant attribute and command lists. This proposal assigns no new endpoint IDs.

## 3. Feature conformance

| Bit | Code | Feature | Conformance |
|---:|---|---|---|
| 0 | CTXT | Home, Away and Sleep context selection | M for the three proposed mappings |
| 1 | SCH | Weekly context scheduling | O, requires CTXT |
| 2 | SUP | Startup context policies | O, requires CTXT |
| 3 | CUST | Shared editable response | O, paired with PM25 in revision 1 |
| 4 | PM25 | PM2.5 response parameters | O for Air Purifier, excluded for Fan and Humidity Conditioner |

M means mandatory, O optional. An enabled feature requires all elements bearing its code. Other feature bits are zero in this revision. The purifier implements `0x1F`. The fan and humidifier examples implement `0x01`. The native Humidistat FeatureMap is an independent bitmap. A device's selected profile or water level never changes this bitmap.

## 4. Data types and catalog

In each structure, fields use consecutive context-specific TLV tags starting at 0 in the listed order. Profile IDs are uint8, local to an endpoint and stable across translation, reboot and catalog reordering. Never identify a profile by label, list position or an ID observed on another device.

| Type | Definition |
|---|---|
| ScenarioEnum | enum8. Home 0, Away 1, Sleep 2 |
| ScenarioMask | bitmap8. Bits 0–2 correspond to scenario enum values |
| ProfileTagEnum | enum8. Standard 0, Quiet 1, EnergySaving 2, Performance 3, Sensitive 4, Balanced 5, Custom 6. These are local draft values |
| ProfileStruct | ProfileID uint8, Label UTF-8 1–32 bytes, ScenarioMask, Tags list of distinct ProfileTagEnum |
| SelectionStruct | Scenario ScenarioEnum, ProfileID uint8 |
| ContextStruct | Away bool, Night bool |
| ParticleResponseStruct | ResponseExponent100 uint16, PM25ThresholdOffset int8 |
| StartUpContextStruct | Away and Night, each enum8 Clear 0, Set 1, Toggle 2 or Restore 3 |
| RuleBodyStruct | Enabled bool, Days bitmap8, LocalMinute uint16, Away and Night each enum8 Unchanged 0, Set 1 or Clear 2 |
| ContextRuleStruct | Slot uint8, Rule RuleBodyStruct |

Each advertised profile SHALL name at least one supported scenario and carry at least one tag. The catalog SHALL cover every supported scenario. Tags describe intent. Quiet does not guarantee a particular sound pressure level. Clients SHOULD keep an already assigned matching profile, choose the sole compatible match when unambiguous and offer a choice for multiple matches. No match means leave the setting unchanged. A cross-device automation can resolve Quiet once per endpoint. There is no broadcast numeric profile ID.

### Example catalogs

| Product | Profile ID and label | Scenarios | Meaning |
|---|---|---|---|
| Purifier | 0 Standard, 1 Silent, 2 Sensitive, 3 Custom | Home, Away | Linear, later, earlier or shared custom response. Silent carries Quiet |
| Purifier | 16 Classic, 17 Quiet, 18 Balanced | Sleep | Existing sleep curves and speed caps. Classic and Quiet carry Quiet, Balanced carries Balanced |
| Fan | 0 Circulation, 1 Gentle | All | Standard or Quiet. Gentle requires a real, confirmable low-noise policy |
| Humidifier | 0 Normal, 1 Quiet | All | Standard or Quiet. The example uses native Sleep when available |

IDs in this table are examples for the two new products. The purifier keeps its earlier proposed IDs. Default purifier assignments are 0, 2 and 17. Fan and humidifier examples use 0, 0 and 1. A device without a genuine quiet behavior SHALL NOT advertise it. A product having only one behavior can use its native clusters alone.

## 5. Attributes and commands

Every attribute is readable and subscribable with View. P denotes persistent configuration, F fixed information, V volatile state and X nullable. All voluntary changes to this extension use commands with Manage privilege. A standard control retains its own access rules.

| ID | Attribute | Type | Quality | Conformance |
|---|---|---|---|---|
| 0x0000 | SupportedProfiles | list of ProfileStruct | F | M |
| 0x0001 | ProfileAssignments | one SelectionStruct per scenario in enum order | P | M |
| 0x0002 | Context | ContextStruct | P | CTXT |
| 0x0003 | SelectedProfile | SelectionStruct | V | M |
| 0x0004 | ActiveProfile | SelectionStruct | V X | M |
| 0x0005 | ApplicationState | enum8 | V | M |
| 0x0006 | Pending | bool | V | M |
| 0x0007 | ApplicationError | enum8 | V | M |
| 0x0010 | ParticleResponse | ParticleResponseStruct | P | PM25 |
| 0x0020 | ContextRules | list of 0–4 ContextRuleStruct, sorted by Slot | P | SCH |
| 0x0021 | StartUpContext | StartUpContextStruct | P | SUP |

| ID | Command | Request in tag order | Conformance |
|---|---|---|---|
| 0x00 | SetProfile | Scenario ScenarioEnum, ProfileID uint8 | M |
| 0x01 | SetContext | Away optional bool, Night optional bool | CTXT |
| 0x02 | SetParticleResponse | ResponseExponent100 uint16, PM25ThresholdOffset int8 | PM25 |
| 0x03 | SetContextRule | Slot uint8, Rule nullable RuleBodyStruct | SCH |
| 0x04 | SetStartUpContext | Away and Night as in StartUpContextStruct | SUP |

**SetProfile** changes only one assignment. Editing a dormant scenario SHALL NOT activate it. **SetContext** requires one or both fields and preserves omitted fields. Apply both flags before resolving the result. **SetParticleResponse** replaces the pair together. **SetContextRule** replaces a slot or deletes it when Rule is null. **SetStartUpContext** replaces both startup policies. Both default to Restore.

Validate and commit each extension request as a unit. Return the Interaction Model status. Success acknowledges durable preferences. Confirmation by the device is reported separately. InvalidCommand covers malformed or empty requests. ConstraintError covers invalid values or incompatible assignments. UnsupportedCommand covers a missing feature command. UnsupportedAccess covers insufficient privilege. ResourceExhausted covers a full store. Other commit failures return Failure. A failed commit leaves the previous preferences intact. A successful no-op need not write storage.

## 6. Policy and confirmation

| Away | Night | Selected scenario |
|---|---|---|
| false | false | Home |
| false | true | Sleep |
| true | false | Away |
| true | true | Away |

Both inputs default to false. Away masks Night without clearing it. The inputs describe user intent and make no claim about observed occupancy or darkness. Context changes SHALL NOT power on an appliance, bypass an interlock or request an unsupported action.

**SelectedProfile** always describes the current assignment. **ActiveProfile** describes the policy confirmed by the appliance, including its scenario. It SHALL be null when confirmation cannot be established. A newly selected profile SHALL NOT be inferred to be active from the success of a request. Pending is true while an application or reconciliation is outstanding. An independent update can coexist with a confirmed active policy.

| ApplicationState | Meaning |
|---|---|
| 0 Unknown | No fresh operating state or capability evidence |
| 1 Unsupported | Companion cannot execute the policy |
| 2 Inactive | Power is off or the appliance has no active demand for the policy |
| 3 Unconfirmed | Application is eligible and awaits confirmation |
| 4 Active | A policy is confirmed. ActiveProfile is present |
| 5 Overridden | The current operating mode takes precedence over the policy. ActiveProfile is null. This state does not identify who changed the mode or when |
| 6 Suspended | Device operation is inhibited by a confirmed local restriction. ActiveProfile is null |

ApplicationError is enum8. None 0, OutOfRange 1, UnsupportedParameters 2, MissingState 3 and StorageFailure 4. Native device alarms remain authoritative. An empty tank does not indicate a profile storage error.

Manual commands from a panel, a standard controller or another authorized fabric take precedence over a pending policy. Do not retry an obsolete intent or continually reassert preferred values. A later explicit scenario transition or applicable profile edit may request a new policy. A standard humidity setpoint edit is orthogonal to Quiet and SHALL survive a context transition. Report only changed attributes under normal Matter subscriptions. Profile changes require no additional polling of remote sensors.

Schedule slots are 0–3. Days bits 0–6 mean Monday through Sunday. Bit 7 is zero. At least one day and one action are required. LocalMinute is 0–1439. Resolve matching slots independently for each input using the lowest applicable slot, then commit both actions together. Preserve existing startup recovery without replaying power or mode changes.

## 7. Humidity Conditioner mapping for Matter 1.7

### 7.1 Native endpoint

The public development model calls the device **Humidity Conditioner** (0x007D, revision 1). A humidifier advertises the HUM feature of Humidistat. A dehumidifier advertises DEHUM. A combination appliance may support both. On a standalone product the proposed EP1 contains these servers in addition to the base Descriptor.

| Standard server | ID | Draft conformance and ownership |
|---|---|---|
| Identify | 0x0003 | Mandatory |
| On/Off | 0x0006 | Mandatory. Lighting feature excluded. Owns power |
| Humidistat | 0x0205 | Mandatory. Owns humidity mode, limits, target and native settings |
| Relative Humidity Measurement | 0x0405 | Optional. Actual humidity, independent of user target |
| Water Tank Level Monitoring | 0x0079 | Optional. Only expose hardware-backed information |
| Fan Control | 0x0202 | Optional. Advertise only supported fan behavior |

**Operating Profiles** is a manufacturer extension. A generic controller can configure the standard server without discovering this extension.

### 7.2 Standard controls

| Humidistat element | Draft ID | Mapping rule |
|---|---|---|
| SupportedModes | 0x0000 | Discover the supported list |
| HumidistatMode | 0x0001 | Humidifier 0, Dehumidifier 1, Auto 2 or FanOnly 3, subject to feature support |
| HumidistatSystemState | 0x0002 | Humidifying 0, Dehumidifying 1, Fan 2 or Idle 3. Read OnOff separately |
| UserSetpoint | 0x0003 | User's requested RH in whole percent when SENSOR is present |
| MinSetpoint, MaxSetpoint, Step | 0x0004–0x0006 | Discover allowed values with SENSOR |
| TargetSetpoint | 0x0007 | Read-only effective target. Required with OPT, otherwise optional with SENSOR |
| MistType | 0x0008 | Required with HUM. Bitmap for supported cold and warm mist choices |
| Continuous | 0x0009 | Present with CONT |
| Sleep | 0x000A | Optional native bool. Discover via AttributeList |
| Optimal | 0x000B | Present with OPT |
| SetSettings | command 0x00 | Native Operate Invoke. Optional fields in tag order are UserSetpoint, HumidistatMode, MistType, Continuous, Sleep and Optimal |

A humidifier maintaining a target with its sensor still uses **Humidifier** mode. Auto in this draft requires HUM, DEHUM and SENSOR together. FanOnly and the optional Fan Control server are distinct capabilities. The percentage used for UserSetpoint is not the hundredths-of-a-percent encoding of a Relative Humidity Measurement reading. For example, 45 means a target of 45% and a measured value of 4250 means 42.50% RH.

**Night is context. Sleep is an appliance setting.** The adapter may translate Quiet to native Sleep=true when that setting is present and the product implements that mapping. A non-quiet profile may restore Sleep=false on an eligible transition. Use the same local handler and validation as the standard server. Send only settings owned by this profile. Preserve UserSetpoint, MistType, Continuous and Optimal. A client making an ordinary adjustment can invoke SetSettings directly. Read back the resulting values. When TargetSetpoint is absent, do not manufacture a separate measured effective target.

When the device is on and the target has been reached, HumidistatSystemState can be Idle while the quiet policy remains confirmed. Off also permits Idle, but invalidates ActiveProfile. A confirmed low-water inhibit takes precedence over the quiet preference. Never infer inhibition from Idle alone or from an arbitrary level threshold.

If Sleep is absent, use a demonstrably supported quiet behavior or omit the Quiet option. Never invent a native Sleep attribute, force FanOnly or use a fabricated mist type. The current HUM conformance expects at least one WARM or COLD feature. **Evaporative products without mist require resolution against the final specification and actual appliance** before advertising either. This remains open for model selection.

### 7.3 Example interaction

A simulated sensor-equipped cold-mist humidifier supports HUM, SENSOR and COLD (native FeatureMap 0x0109), optional Sleep and optional TargetSetpoint. The initial target of 45% and the example limits are test data.

1. An ordinary controller sets UserSetpoint to 45. The server confirms the accepted value.
2. The extension receives SetContext with Night true. The Sleep assignment selects Quiet. The only native change required is Sleep=true.
3. The appliance confirms the quiet policy. Both selected and active profiles identify Quiet. Reaching the humidity target may move the native state to Idle.
4. A user changes the native setpoint to 50. The new target remains the user's choice. A later Away transition selects the configured Away policy and does not restore 45.
5. The user manually disables native Sleep during a quiet context. The assignment remains saved. Report Overridden and stop reasserting it.

### 7.4 SDK drift and day-zero integration

The project's CHIP pin contains an older provisional Humidifier/Dehumidifier model outside its 1.6.1 device library. The newer draft changes paths and enumeration values despite retaining the cluster ID and revision. The pinned ESP-Matter Humidistat initialization callbacks are empty.

| Field | Local provisional schema | Examined 1.7 snapshot |
|---|---|---|
| Attribute 0x0000 | Mode | SupportedModes |
| Attribute 0x0001 | SystemState | HumidistatMode |
| Attribute 0x0002 | UserSetpoint | HumidistatSystemState |
| Attribute 0x0003 | MinSetpoint | UserSetpoint |
| Sleep | 0x0009 | 0x000A |
| Mode value 0 | Off | Humidifier |

Select a single compatible SDK model, generated metadata and server implementation per build. Do not mix the provisional local table with newer enum definitions. Require real readback of native settings and confirmed device action before claiming day-zero support. The exact final release and appliance variant remain open. No 1.7 or humidity code needs to be linked into the current purifier image for this design.

## 8. Purifier and fan mappings

The purifier retains the existing shared Custom values. ResponseExponent100 accepts 60, 70, 80, 90, 100, 115, 130, 150, 175 and 200. Default is 100. PM25ThresholdOffset accepts −20 through +40 µg/m³ in increments of five. Default is zero. The offset shifts response anchors while leaving the sensor value unchanged. The operating controller retains its lower bound on the first shifted anchor.

Map Sleep to the existing Sleep set and Home or Away to the corresponding Auto profile. Keep the existing freshness, matching revision, power, active curve and nonzero demand conditions for ActiveProfile. This nonzero-demand condition is specific to the purifier. Do not transfer it to Humidistat. The purifier follows the migration from experimental selectors described in [the endpoint contract](MATTER_ENDPOINTS.md). Before 1.0, unused endpoint and vendor IDs are available for reuse.

For a purifier, derive ApplicationState from the [current controller session](AUTO_CURVE.md#host-states).
Use the first matching row. Pending and ApplicationError are independent of this decision.

| Controller evidence | ApplicationState |
|---|---|
| H1 or H2, no curve support | 1 Unsupported |
| H0, H3 or a stale report | 0 Unknown |
| S2, or power off in S3 | 2 Inactive |
| S3 with power on and a mode other than Auto or Sleep | 5 Overridden |
| S3 in Auto or Sleep with zero ramp demand | 2 Inactive |
| S3 with nonzero demand and a confirmed revision and parameters for the running set | 4 Active |
| S3 with nonzero demand awaiting that confirmation | 3 Unconfirmed |

Only Active carries an ActiveProfile. The current purifier adapter does not emit
6 Suspended. A client seeing Overridden can show the current appliance mode
when available. It SHALL NOT attribute the change to a manual action based
on ApplicationState alone.

The fan adapter may select a supported speed policy through the native fan controller. A manual speed request wins over pending context changes. A sleeping household does not imply the fan implements a particular wind simulation. Only expose optional effects that the appliance supports.

### 8.1 Purifier setup on iOS and Android

Discover the server on the Air Purifier endpoint by Descriptor.ServerList
using the existing authorized fabric. The current profiles are mb3, meb1,
mb5, vb4 and za1. A version string or product name alone does not establish
support. Omit these controls if the server is absent. Read ClusterRevision,
FeatureMap, AttributeList and AcceptedCommandList before rendering the
corresponding settings. Use a single panel in the existing setup flow.

| Setup control | Source | Action |
|---|---|---|
| Home, Away and Sleep preferences | SupportedProfiles filtered by ScenarioMask, current ProfileAssignments | SetProfile for the edited scenario, preserving its public profile ID |
| Away and Night | Context | SetContext with the changed fields. Send both together for a joint edit |
| Custom response | ParticleResponse, when CUST and PM25 are advertised | Send both fields in SetParticleResponse on Apply. Show the exponent divided by 100 and offset in µg/m³ |
| Context schedules | ContextRules when SCH is advertised | Edit slots 0–3, enable or disable with SetContextRule. Deletion requires explicit null |
| Startup behavior | StartUpContext when SUP is advertised | Send both policies together in SetStartUpContext. Restore is 3 |
| Selection and operation | SelectedProfile, ActiveProfile, ApplicationState, Pending and ApplicationError | Read and subscribe. Display confirmation separately from the saved preference |

Read actual preferences before editing. Opening or skipping setup sends no
mutating commands. A client with View alone can inspect the configuration.
Surface access denial and storage failures without claiming a change.
After Success, read back the affected configuration or observe its subscription.
When an MCU is unsupported the ESP32 still saves preferences. An unconfirmed
profile, a null ActiveProfile and a confirmed profile are distinct outcomes.
Do not infer commissioning failure from any of them.

The [fixture](../tests/fixtures/purifier_endpoints_9004.json) defines the
catalog, features and fresh-flash values. The [mobile setup vectors](../tests/fixtures/operating_profiles_commands.tsv)
use anonymous Matter TLV command structures, without an Invoke envelope.
All structure fields use context tags. In particular, encode a positive
PM25ThresholdOffset as a signed integer too. The [host codec test](../tests/operating_commands_test.cpp)
decodes these vectors with CHIP and the actual production code.

## 9. Conformance examples

| Case | Stimulus | Expected result |
|---|---|---|
| OPRF-01 | Set Away and Night together, then clear Away only | Select Away, then Sleep. Preserve Night |
| OPRF-02 | Change a dormant assignment or a profile while off | Save without powering on |
| OPRF-03 | Assign an incompatible ID, then supply an invalid custom pair | No partial commit |
| OPRF-04 | Select Quiet across different products | Resolve tags per endpoint without assuming a shared numeric ID |
| OPRF-05 | Ask a humidifier for ParticleResponse | Attribute absent, command unavailable |
| OPRF-06 | Use only native controls | Normal humidity control without any profile client |
| OPRF-07 | Set 45% and observe 4250 in the measurement cluster | Display requested 45% and measured 42.50% separately |
| OPRF-08 | Enter Night, change target to 50, enter Away | Preserve 50. Native Sleep changes only when supported |
| OPRF-09 | Target reached while on, then power off | Idle can persist. Confirmed profile clears at power-off |
| OPRF-10 | Manual Sleep change conflicts with Quiet | Report override. No repeated write |
| OPRF-11 | No Sleep attribute and no other quiet behavior | No Quiet entry or unsupported command |
| OPRF-12 | Humidifier-only model maintains a setpoint | Humidifier mode retained. Auto unavailable |
| OPRF-13 | Confirmed water inhibit followed by context changes | No forced operation or alarm suppression |
| OPRF-14 | Missing temperature, RH or tank measurement | No invented reading, actuator state or capability |
| OPRF-15 | Compare the local and proposed standard paths | Bind the correct schema. No hardcoded writes across snapshots |
| OPRF-16 | Compare desktop simulation and signed target | Record flash, padding and heap on each actual target independently |
| OPRF-17 | A powered S3 purifier reports Favorite with no evidence of a recent user action | Overridden, null ActiveProfile, no attribution to a person |
| OPRF-18 | A powered S3 purifier in Sleep reports zero ramp demand | Inactive, null ActiveProfile, saved assignment unchanged |

These are proposed test cases. The interactive example is a policy demonstration, not an implementation of Matter transport, MCU feedback or release qualification.

## 10. References and status

The public snapshot used here is connectedhomeip `8f6d27359df5de799ecdf4ff287028dd1c7a59af`. The development XML is evidence for this design, subject to change before adoption.

- [Humidity Conditioner device requirements](https://github.com/project-chip/connectedhomeip/blob/8f6d27359df5de799ecdf4ff287028dd1c7a59af/data_model/1.7/device_types/HumidityConditioner.xml#L60-L91)
- [Humidistat features, attributes and SetSettings](https://github.com/project-chip/connectedhomeip/blob/8f6d27359df5de799ecdf4ff287028dd1c7a59af/data_model/1.7/clusters/Humidistat.xml#L60-L357)
- [Humidistat server and native dispatch](https://github.com/project-chip/connectedhomeip/blob/8f6d27359df5de799ecdf4ff287028dd1c7a59af/src/app/clusters/humidistat-server/HumidistatCluster.cpp#L843-L897)
- [Air Purifier](https://github.com/project-chip/connectedhomeip/blob/8f6d27359df5de799ecdf4ff287028dd1c7a59af/data_model/1.7/device_types/AirPurifier.xml) and [Fan](https://github.com/project-chip/connectedhomeip/blob/8f6d27359df5de799ecdf4ff287028dd1c7a59af/data_model/1.7/device_types/Fan.xml)
- [Older CHIP Humidistat schema in the project's SDK](https://github.com/project-chip/connectedhomeip/blob/0998b87db7aeed765852b778e79cb7d2afb1f909/src/app/zap-templates/zcl/data-model/chip/humidistat-cluster.xml#L32-L159) and [ESP-Matter integration](https://github.com/espressif/esp-matter/blob/ce699aebe332df35bda1c656aa9f8d3c65d940d8/components/esp_matter/data_model_provider/clusters/humidistat/integration.cpp#L18-L22)

This independent contract defines the development ID, profile catalog, privileges and mappings. The [endpoint registry](MATTER_ENDPOINTS.md) records the historical paths. The [AutoCurve guide](AUTO_CURVE.md) covers purifier execution and persistence.
