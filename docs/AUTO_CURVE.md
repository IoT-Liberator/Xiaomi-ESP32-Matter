# AutoCurve on the Mi Air Purifier 3H

**ESP32 0.9.2 stores AutoCurve profiles and exposes their Matter selectors.
The released 3H controller 0.9.1 uses six Auto steps and a fixed Sleep
speed.** Changing a selector saves the preference. It does not activate
continuous fan control on the released controller.

The [MCU AutoCurve implementation](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/v0.9.1/docs/AUTO_CURVE.md)
uses a 60-second PM2.5 mean to calculate a continuous target. Only
`sim-curve-forced` exercises this path with synthetic calibration points.
The ESP32 receives the controller's capabilities over
[MIIO service 91](MIIO_EXTENSIONS.md).

| Configuration | What the owner can expect |
| --- | --- |
| 3H ESP32 with extensions and original v17 MCU | Profile selectors and local storage. Ordinary Auto and Sleep. No service 91. |
| 3H ESP32 with extensions and project MCU 0.9.1 | Profile selectors and local storage. The MCU supports service 91, but leaves the curve capability clear. |
| 3H simulator with forced curves | Profile synchronization, continuous response, context-driven mode changes and the controller's mean when available. |
| 3H without extensions, or other ESP32 profiles | No AutoCurve selectors or context rules. |

The extension build uses `PURIFIER_PROFILE=mb3` and `CONFIG_MCU_MIIO_EXT=y`.
[External Auto](MATTER_FEATURES.md#external-binding) is a separate ESP32
feature that uses a bound Matter sensor.

## Matter endpoints

The [selector definitions](../main/autocurve_matter.c) use standard Mode
Select clusters. Controllers can display a subset of these endpoints.

| Endpoint | Selector | Mode IDs | Default |
| ---: | --- | --- | --- |
| 6 | `Auto profile: home` | 0 Standard, 1 Silent, 2 Sensitive, 3 Custom | Standard |
| 7 | `Sleep profile` | 0 Classic, 1 Quiet, 2 Balanced | Quiet |
| 10 | `Auto profile: away` | Same choices as endpoint 6 | Sensitive |
| 11 | `Auto custom gamma` | 0–9 in the gamma table below | 4 (1.00) |
| 12 | `Auto custom offset` | 0–12 in steps of five from −20 to +40 | 4 (0) |

Endpoints 8 and 9 represent the internal Away and Night switches. The
firmware creates and checks them, then disables them after startup so home
apps do not list them as sockets. The context rules can still change both
flags. Endpoint IDs 10–12 stay fixed.

`ChangeToMode` requires **Manage** privilege. An invalid selector value
returns `InvalidCommand`. A successful response means the ESP32 committed
the setting. See `CurveApplied` below to check whether the MCU is using it.

## Profiles

The ESP32 prepares two parameter sets. Auto uses the Away profile when
Away is on and the Home profile otherwise. Sleep uses the Night profile.
Both Auto selectors share the same Custom values.

| Set | Profile | Gamma | Offset | Cap |
| --- | --- | ---: | ---: | ---: |
| Auto | Standard | 1.00 | 0 | 5 |
| Auto | Silent | 1.60 | 0 | 5 |
| Auto | Sensitive | 0.60 | 0 | 5 |
| Auto | Custom | Endpoint 11 | Endpoint 12 | 5 |
| Sleep | Classic | 1.00 | 0 | 0 |
| Sleep | Quiet | 2.00 | +15 | 2 |
| Sleep | Balanced | 1.50 | 0 | 3 |

Gamma choices by index are 0.60, 0.70, 0.80, 0.90, 1.00, 1.15, 1.30,
1.50, 1.75 and 2.00. Cap 5 leaves the curve uncapped. The other caps
select controller speed limits. The [parameter table](../main/autocurve_state.c)
defines these values. They are simulator inputs without physical calibration.

## EP1 attributes

The extension build adds eight attributes to the [purifier vendor cluster](MATTER_FEATURES.md)
`0xFFF2FC00` on endpoint 1. They are absent in AutoCurve safe mode.

| ID | Name | Type and access | Meaning |
| ---: | --- | --- | --- |
| 36 | `CurveDesired` | uint8, read | Selected set and profile, or `0xFF` when the peer has no curve support |
| 37 | `CurveApplied` | nullable uint8, read | Confirmed set in use, or null |
| 38 | `CurvePending` | bool, read | A set awaits confirmation, an operation is uncertain or a context switch is in progress |
| 39 | `CurveError` | uint8, read | 0 clear, 1 out of range, 2 unsupported, 3 missing state, 4 storage failure |
| 40–43 | `ContextRule0` through `ContextRule3` | uint32, read/write | Local context rules, requiring Manage to write |

For attributes 36 and 37, bits 0–1 hold the profile ID. Bit 2 selects
Auto (0) or Sleep (1). Bit 4 means Away and bit 5 means Night.
`CurveApplied` requires a fresh report, a confirmed revision in this session,
power on, mode Auto or Sleep and a nonzero ramp command.

With the released 0.9.1 MCU, normal readings after the probe are
`CurveDesired=0xFF`, `CurveApplied=null`, `CurvePending=false` and
`CurveError=0`. The selector values remain readable. A clear error alone
does not establish that the controller runs a curve.

## Context rules

The four context rules set Away and Night independently of the ordinary
[power and mode schedules](MATTER_FEATURES.md#local-schedules). Both flags
default to off. Night selects Sleep only while Away is off. Away takes
precedence and selects Auto with the Away profile.

| Bits | Meaning |
| --- | --- |
| 0–10 | Local minute of day, 0–1439 |
| 11–14 | Reserved, zero |
| 15–16 | Night, 0 unchanged, 1 on, 2 off |
| 17–18 | Away, 0 unchanged, 1 on, 2 off |
| 19–23 | Reserved, zero |
| 24–30 | Weekday mask, Monday through Sunday |
| 31 | Enabled |

Zero clears a slot. Any other rule requires a day and at least one action,
even when disabled. Action 3, a nonzero reserved bit or an invalid minute
returns `ConstraintError`. For example, `0xFF008528` sets Night on every
day at 22:00 and `0xFF0101A4` clears it every day at 07:00. If several
rules match, the lowest slot naming each flag wins. Both changes commit
together.

The live scheduler processes new local minutes, skips the first minute and
does not replay missed or repeated minutes. Once UTC and the local offset
are known, boot recovery considers the latest occurrence for each flag in
the previous seven days. It uses the current offset for that whole period.
Only a newer occurrence supersedes a saved change. A change made without
a known timestamp is preserved. Recovery updates the saved contexts without
switching the running mode.

## The persistent state

The [state codec](../main/autocurve_state.c) and [NVS store](../main/autocurve_store.c)
keep two records, `state_a` and `state_b`, in the `autocurve` namespace.
Each encodes 65 bytes as Base64, including a version, generation, profiles,
custom settings, context flags and timestamps, startup policies, four rules,
both set revisions and a CRC-32. The newest valid generation wins. With
no valid records the ESP32 uses defaults.

A full store returns `ResourceExhausted` without changing the saved selection.
Other write failures return `Failure` and can leave the store degraded until
restart. An unreadable namespace at startup leads to safe mode.

A saved `StartUpOnOff` policy can leave a flag unchanged, clear it, set it
or toggle it. The one-use `su_skip` marker skips these policies when it
matches the newly booted OTA version. Failure to save that marker allows
the update to proceed. A [factory reset](LIFECYCLE_RECOVERY.md) first
commits profile defaults and clears the marker. Failure to commit defaults
stops that reset before clearing the remaining setup.

## Safe mode

The [startup supervisor](../main/matter_autocurve.cpp) checks the endpoint
group against its [expected composition](../main/matter_autocurve_composition.h).
Creation failure, interrupted startup, a 60 s timeout or a failed check
causes the next boot to omit endpoints 6–12 and attributes 36–43. The
base node on endpoints 0–5 remains available. A storage read failure
can omit the group immediately.

The [RTC record](../main/autocurve_safe.c) keeps safe mode across software
restarts of the same image. A power cycle, brownout or different image
allows a fresh attempt. This state is independent of the installed
controller's curve capability.

## Host states

The following states describe the [ESP32 synchronization logic](../main/autocurve_sync.c).
The released MCU normally reaches H2. The remaining states describe
negotiation and the simulator's continuous-control path.

| State | Meaning |
| --- | --- |
| H0 | Probe or capability read pending |
| H1 | Ordinary MIIO only |
| H2 | Service 91 available without the curve capability |
| H3 | Curve capability present, awaiting the first state report |
| S2 | Capability present but the reported curve is inactive |
| S3 | Capability present and the reported curve is active |

## On the link

The [ESP32 adapter](../main/autocurve_link.c) requires mask value `0x02`
in `91:2` to synchronize profiles. A 3H can answer `91:30` even when this
bit is clear. The adapter only consumes curve reports in eligible sessions.
A new MCU identity or a change in eligibility discards outstanding curve
operations and confirmations.

### The curve writes on the wire

[Service 91](MIIO_EXTENSIONS.md#5-curves) defines the records. The ESP32
reads state at `91:30`, sends parameters to `91:31`, requests a conditional
mode change at `91:32` and sends conditional power or mode at `91:33`.
The MCU checks generation and revision where applicable. A stale request
returns `-4006`. Ordinary power and mode remain available without curves.

### Loading the sets

For an eligible session, synchronization begins after the Matter group has
started and the first state report has arrived. The ESP32 commits new
revisions before transmission, then sends both sets. Acknowledgement plus
a matching report confirms the revision and parameters. Revisions run from
1 through 65535 and wrap to 1.

- The first report is requested up to three times at 2 s intervals. A
  missing report then sets error 3. Periodic reads run every 10 s.
- A missing confirmation triggers readback after 500 ms. A busy response
  allows up to five attempts spaced by at least 200 ms. An uncertain
  outcome triggers reconciliation against a new state report.
- After 25 s without a state report the ESP32 probes the controller again.

### Switching between Auto and Sleep

Only S3 can [switch modes from context](../main/autocurve_switch.c).
Changes settle for 300 ms. The purifier must be on in Auto or Sleep,
external Auto must be inactive and both sets must be confirmed. A switch
uses the generation from before the first change. A newer panel command
wins. A new user command or profile edit cancels an unsent switch.
The ESP32 does not repeat a switch with a stale or unknown outcome.
A reported context switch does not start the 30-minute manual hold.

### FanMode Auto

With the released MCU, Sleep normally appears as Low in Fan Control and
Sleep in Mode Select. In S3 the ESP32 reports Sleep as FanMode Auto.
[An Auto request](../main/autocurve_start.c) preserves Sleep when already
running in Sleep. If off, the ESP32 waits for the selected set to be confirmed
before requesting a conditional start. An outstanding power or mode change
can return Busy.

### Program actions

In S2 and S3, power and mode schedules can use `91:33` with the last
reported generation. Otherwise the ESP32 uses ordinary MIIO. The ESP32
admits a scheduled action only within its local minute. A queued command
still has the [UART request deadline](MIOT_PROTOCOL.md#timeouts-and-link-recovery).

## Information (EP2)

The 3H extension build declares a PM2.5 maximum of 1,000 µg/m³ on endpoint
2. The original controller supplies up to 600 µg/m³. An armed project MCU
can supply up to 1,000 µg/m³. Xiaomi clients receive up to 600 µg/m³.

The PM2.5 cluster declares a 60 s averaging window. The
[average getter](../main/autocurve_link.c) needs an eligible curve session,
a valid mean and a state report no older than 25 s. A PM fault also
invalidates the reading. **The released 0.9.1 MCU leaves the Matter
average null**, even though its own firmware maintains a mean.

## Verification

[Host tests](VALIDATION.md) cover profile storage, selectors, context rules,
startup supervision and [synchronization against a scripted peer](../tests/autocurve_link_test.c).
The [MCU simulation](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/v0.9.1/docs/AUTO_CURVE.md#2-continuous-response-on-3h)
uses synthetic speed anchors. Physical calibration and controller UI behavior
need separate [hardware checks](HIL_TESTING.md).
