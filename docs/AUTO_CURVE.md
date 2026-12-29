# AutoCurve

**The [Operating Profiles contract](OPERATING_PROFILES.md) defines the
Matter interface to AutoCurve.** All five purifiers use the same server
on EP1 in the extension build outside safe mode. The controller publishes
the curve capability (value `0x02` of `91:2`) when it can run the curve.
Without it, the ESP32 can still save profiles and the MCU retains ordinary
Auto and Sleep behavior.

The [MCU AutoCurve implementation](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/AUTO_CURVE.md)
uses a 60-second PM2.5 mean to calculate a continuous target. The ESP32
receives the controller's capabilities over [MIIO service 91](MIIO_EXTENSIONS.md)
and has no list of models for this.

| Controller | What the owner can expect |
| --- | --- |
| Original firmware | Stored profiles and local configuration. Ordinary Auto and Sleep. No service 91. |
| Project firmware without the curve capability | Stored profiles and local configuration. Ordinary Auto and Sleep. |
| Project firmware with the curve capability | Profile synchronization, continuous response, context-driven mode changes and the controller's mean when available. |

A build with `CONFIG_MCU_MIIO_EXT=n` omits Operating Profiles and context rules.
[Cooperative Auto](COOPERATIVE_AUTO.md) supplies external observations
when the controller advertises the independent capability bit 256. The
controller still selects the fan speed.

## Matter endpoints

Read Descriptor.ServerList on EP1 and discover `0xFFF2FC01`. The
[registered server](../main/matter_autocurve.cpp) requires View to read
and Manage for unicast commands. Use [the migration table](MATTER_ENDPOINTS.md#migrating-from-094-to-operating-profiles)
for historical selector paths. The current build neither forwards commands
to those addresses nor reserves their IDs. Rediscover the server after an upgrade.

The public IDs of the three Sleep profiles are 16, 17 and 18. Binary
storage and the two MCU parameter sets retain their original encoding.
The [profile mapping](../main/operating_assignment.h) is shared by the
[command decoder](../main/operating_commands.h) and [value encoder](../main/operating_values.h).

## Profiles

The ESP32 prepares two parameter sets. Auto uses the Away profile when
Away is on and the Home profile otherwise. Sleep uses the Night profile.
Both Auto assignments share the same Custom values.

| Set | Profile | Gamma | Offset | Cap |
| --- | --- | ---: | ---: | ---: |
| Auto | Standard | 1.00 | 0 | 5 |
| Auto | Silent | 1.60 | 0 | 5 |
| Auto | Sensitive | 0.60 | 0 | 5 |
| Auto | Custom | ResponseExponent100 / 100 | PM25ThresholdOffset | 5 |
| Sleep | Classic | 1.00 | 0 | 0 |
| Sleep | Quiet | 2.00 | +15 | 2 |
| Sleep | Balanced | 1.50 | 0 | 3 |

The allowed Custom exponents are 0.60, 0.70, 0.80, 0.90, 1.00, 1.15, 1.30,
1.50, 1.75 and 2.00. Cap 5 leaves the curve uncapped. The other caps
select controller speed limits. The [parameter table](../main/autocurve_state.c)
defines these values. They are simulator inputs without physical calibration.

## EP1 attributes

The [cluster definition](OPERATING_PROFILES.md#5-attributes-and-commands)
describes the catalog, assignments and separate context inputs. A successful
command confirms the ESP32 stored the preference. SelectedProfile follows
the saved preferences even when the companion does not support AutoCurve.
ActiveProfile is nullable and requires a fresh report, confirmed revision
and matching parameters in the current session, power on, mode Auto or
Sleep and nonzero ramp demand. The adapter publishes a single coherent
status snapshot with change notifications. A previous confirmation
ceases to apply if the MCU reports different parameters.

## Context rules

The four context rules set Away and Night independently of the ordinary
[power and mode schedules](MATTER_FEATURES.md#local-schedules). Both flags
default to off. Night selects Sleep only while Away is off. Away takes
precedence and selects Auto with the Away profile.

Use SetContextRule with a slot and a nullable RuleBodyStruct. An explicit
null clears the slot. The bit layout below is internal to storage. Clients
send typed fields and never write packed integers.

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
is invalid. For example, `0xFF008528` sets Night on every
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
keep two binary records, `bin_a` and `bin_b`, in the `autocurve` namespace.
Each 65-byte blob contains a version, generation, profiles,
custom settings, context flags and timestamps, startup policies, four rules,
both set revisions and a CRC-32. The newest valid generation wins. With
no valid binary records the ESP32 uses defaults. Existing development
units with only text records start with those defaults. Reapply custom
profiles, contexts, startup policies and rules after upgrading.

A full store returns `ResourceExhausted` without changing the saved selection.
Other write failures return `Failure` and can leave the store degraded until
restart. An unreadable namespace at startup leads to safe mode.

A saved `StartUpContext` policy can leave a flag unchanged, clear it, set it
or toggle it. The one-use `su_skip` marker skips these policies when it
matches the newly booted OTA version. Failure to save that marker allows
the update to proceed. A [factory reset](LIFECYCLE_RECOVERY.md) first
commits profile defaults and clears the marker. Failure to commit defaults
stops that reset before clearing the remaining setup.

## Safe mode

The [startup supervisor](../main/matter_autocurve.cpp) checks the EP1 server and its [published metadata](../main/matter_autocurve_check.cpp).
Creation failure, interrupted startup, a 60 s timeout or a failed check
causes the next boot to omit Operating Profiles. The
base node on endpoints 0–3 remains available. A storage read failure
can omit the group immediately.

The [RTC record](../main/autocurve_safe.c) keeps safe mode across software
restarts of the same image. A power cycle, brownout or different image
allows a fresh attempt. This state is independent of the installed
controller's curve capability.

## Host states

The following states describe the [ESP32 synchronization logic](../main/autocurve_sync.c).
The released 0.9.1 MCU normally reaches H2. In [cooperative simulation](../sim/cortexsim/test_cooperative.py)
all five models expose active curves. The ESP32 selects the state from
the capability mask and current reports.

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
in `91:2` to synchronize profiles. A controller can answer `91:30` even when this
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
Changes settle for 300 ms. The purifier must be on in Auto or Sleep
and both sets must be confirmed. A switch uses the generation from before
the first change. A newer panel command
wins. A new user command or profile edit cancels an unsent switch.
The ESP32 does not repeat a switch with a stale or unknown outcome.
A reported context switch does not start the 30-minute manual hold.

### FanMode Auto

With the 0.9.1 MCU, Sleep normally appears as Low in Fan Control and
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

The image declares a PM2.5 maximum of 1,000 µg/m³ on endpoint
2. The original controller supplies up to 600 µg/m³. An armed project MCU
can supply up to 1,000 µg/m³. Xiaomi clients receive up to 600 µg/m³.

The PM2.5 cluster declares a 60 s averaging window. The
[average getter](../main/autocurve_link.c) needs an eligible curve session,
a valid mean and a state report no older than 25 s. A PM fault also
invalidates the reading. **The released 0.9.1 MCU leaves the Matter
average null**, even though its own firmware maintains a mean.

## Verification

[Host tests](VALIDATION.md) cover profile storage, commands, context rules,
startup supervision and [synchronization against a scripted peer](../tests/autocurve_link_test.c).
The [MCU simulation](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/v0.9.1/docs/AUTO_CURVE.md#2-continuous-response-on-3h)
uses synthetic speed anchors. Physical calibration and controller UI behavior
need separate [hardware checks](HIL_TESTING.md).
