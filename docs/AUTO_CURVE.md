# Auto and Sleep curve profiles: the ESP32 side

The MCU runs Auto and Sleep as continuous curves from the 60 s PM2.5 average to the fan command
([rust-rewrite/AUTO_CURVE.md](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/AUTO_CURVE.md)). It keeps two parameter sets in RAM,
`auto` and `sleep`, and knows nothing about profiles. The ESP32 keeps the profiles, the Away and
Night contexts and the context rules, loads both sets after every arming of the MCU's MIIO
extensions (service 91, [MIIO_EXTENSIONS.md](MIIO_EXTENSIONS.md)) and decides when Auto and Sleep
change places. All of it exists only in the images built with `CONFIG_MCU_MIIO_EXT`; the
MIIO-only image contains none of it.

This document grows with the work. Done so far: the persistent state, the Matter endpoints 6 to
12 with their StartUpOnOff and their safe mode, the loading of the sets with the host states
(`main/autocurve_sync.h`) and the switching between Auto and Sleep (`main/autocurve_switch.h`),
both over service 91 ("On the link"), the EP1 attributes 36-43 ("EP1 attributes") and FanMode
Auto on EP1 ("FanMode Auto"). The context rules run live and at boot (`matter_autocurve::tick`),
and the power and mode actions of the schedule rules 16-19 go out conditionally ("Program
actions").

## Profiles

| Day profile (set `auto`) | ID | gamma | offset | cap |
|---|---|---|---|---|
| Standard | 0 | 1.00 | 0 | 5 |
| Silent | 1 | 1.60 | 0 | 5 |
| Sensitive | 2 | 0.60 | 0 | 5 |
| Custom | 3 | from its gamma index | from its offset index | 5 |

| Night profile (set `sleep`) | ID | gamma | offset | cap |
|---|---|---|---|---|
| Classic | 0 | 1.00 | 0 | 0 (stock Sleep) |
| Quiet | 1 | 2.00 | +15 | 2 |
| Balanced | 2 | 1.50 | 0 | 3 |

Silent, Sensitive, Quiet and Balanced are provisional, tuned on the bench. The Custom gamma is an
index into 0.60 0.70 0.80 0.90 1.00 1.15 1.30 1.50 1.75 2.00; the Custom offset an index into
-20 to +40 in steps of 5. The `auto` set is the away profile while Away is on, else the home
profile; the `sleep` set is the night profile.

## The persistent state (`main/autocurve_state.h`, `main/autocurve_store.h`)

Stored together: the home, away and night profiles, the Custom gamma and offset, the Away and
Night switches with their time marks, their StartUpOnOff policies, the four context slots and,
for each set, its current revision with its snapshot. Apart from it there is only the one-time key
`su_skip` (StartUpOnOff below).

**Format.** Namespace `autocurve` in the `nvs` partition, two records `state_a` and `state_b`,
each a string: the base64 of 65 bytes, little-endian:

| Bytes | Field |
|---|---|
| 1 | version, 1 |
| 4 | generation |
| 5 | home, away, night, Custom gamma index, Custom offset index |
| 1 | bit 0 Away, bit 1 Night |
| 8 + 8 | time marks of Away and Night |
| 1 + 1 | StartUpOnOff of Away and Night: 0xFF null, 0 off, 1 on, 2 toggle |
| 4 x 4 | context slots 0-3 |
| 2 x 8 | per set (`auto`, then `sleep`): revision u16, gamma x100 u16, offset i8, cap u8, profile u8, bit 0 Away and bit 1 Night of the snapshot |
| 4 | CRC-32 of everything before it |

89 bytes with the terminator, one NVS string of 4 entries. A write goes to the older record with
the next generation; the newer of two valid records is the one with
`(int32_t)(A.gen - B.gen) > 0`, so the order holds across the wrap. A record with another version,
a wrong CRC, a field outside its domain, the wrong NVS type or a wrong length counts as absent.
Neither valid: home Standard, away Sensitive, night Quiet, Custom 1.00 and 0, both switches off and
never changed, no revisions, null policies, empty slots.

**Results of a write.** Success after the commit only. No space: refused, the state unchanged.
Any other error: unknown whether it reached the flash, so the store is degraded until the next
boot and refuses every later write without trying. An error opening the namespace at boot, other
than "absent", gives no defaults: the caller starts in safe mode.

**Time marks.** 0: never changed. 1: changed without a known time. From 2: UTC seconds since the
Unix epoch; a moment in the CHIP epoch gets 946 684 800 added first.

**Revisions.** Each set has a current revision, 1 to 65535 and then 1 again, with an immutable
snapshot `{rev, parameters, profile, Away, Night}`. Any change of the snapshot, a profile or a
switch with the same parameters included, takes a new revision in the same commit. A fresh state
has none; both sets get one at the first eligible session.

**Factory reset.** Writes the default record as the next generation after reading both records
again, so it works in safe mode. Refused when the store is degraded or the write fails. The
ESP32 factory reset (`matter_lifecycle.cpp`) runs it first, under the port lock
(`matter_autocurve::factory_reset`): when it fails the whole reset is refused with `Failed` and
nothing else is erased; when it succeeds `su_skip` is erased too, then the preferences and the SDK
as before, and no later change of the state reaches NVS on this boot (an OTA's `su_skip` included).
If a later step of the reset fails, the device keeps running with the defaults stored and refuses
to store profile changes until the next boot.

## Context rules (attributes 40-43, `ctx[0..3]`)

| Bits | Meaning |
|---|---|
| 0-10 | minute of the day |
| 11-14 | zero |
| 15-16 | Night: 0 unchanged, 1 on, 2 off |
| 17-18 | Away: 0 unchanged, 1 on, 2 off |
| 19-23 | zero |
| 24-30 | days, Monday to Sunday |
| 31 | enabled; a disabled slot is kept and read back exactly, but never occurs |

0 is an empty slot. A nonzero value is refused when a context field is 3, a reserved bit is set,
neither switch is named, the minute is 1440 or more, or no day is set. Example, daily: 22:00 Night
on = `0xFF008528`, 07:00 Night off = `0xFF0101A4`. In the same minute, for each switch the lowest
slot naming it wins; both switches change together.

**Live**, at each new local minute (the first minute after boot, a repeated or a backward minute
do nothing, and missed minutes are not caught up, as for the schedule rules 16-19): the actions
due change both switches in one commit and one evaluation of the contexts, like a Matter command,
so they can switch Auto and Sleep. The time mark is the moment of the occurrence.

**Recovery at boot**, once UTC and the local offset are known: for each switch, the last
occurrence of the last 7 days applies only when it is newer than the switch's time mark (never
changed: any is newer; changed without a time: none is). A newer occurrence moves the mark even
when the switch already has the value, so an older one cannot apply at a later recovery. A local
minute skipped by a clock change has no occurrence; a repeated one counts once, at its first
instance. Recovery never changes the mode. The offset used for every past occurrence is today's
(the pinned SDK keeps no history of the zone and DST offsets).

**StartUpOnOff**, once per boot before Matter starts: null nothing, 0 off, 1 on, 2 toggle. A
switch it changes gets the mark "changed without a known time". Not after an OTA, once: both OTA
paths write the one-time key `su_skip` with the target's version before the boot partition
changes (not when the store is degraded or the endpoints are absent; a failed write lets the OTA
go on). The boot that reads its own version there skips the policies; the key is erased whatever
it says. An OTA made by an image without this rule skips nothing. If the changed state cannot be
stored, the switches keep their stored values.

## Matter endpoints (`main/matter_autocurve.cpp`, `main/autocurve_matter.h`)

Created at boot only, in order, after endpoint 5 and before Matter starts, beside it under the root
node; the image built with the MIIO extensions always has all of them, and EP1 is unchanged.

| EP | Device type | Clusters | Name (Mode Select Description) | Tag, Common Number |
|---|---|---|---|---|
| 6 | Mode Select 0x0027 rev 1 | Descriptor (TagList), Mode Select | `Auto profile: home` | 1 `home` |
| 7 | Mode Select | the same | `Sleep profile` | 2 `sleep` |
| 8 | On/Off Plug-in Unit 0x010A rev 4 | Descriptor (TagList), Identify, Scenes Management, Groups, On/Off (Lighting) | | 1 `away` |
| 9 | On/Off Plug-in Unit | the same | | 2 `night` |
| 10 | Mode Select | Descriptor (TagList), Mode Select | `Auto profile: away` | 3 `away` |
| 11 | Mode Select | the same | `Auto custom gamma` | 4 `gamma` |
| 12 | Mode Select | the same | `Auto custom offset` | 5 `offset` |

Endpoints 8 and 9 are created and checked at every start, then disabled once the server has started (since 2026-12-10): controllers do not see them (Apple Home listed them as two power sockets), and 10 to 12 keep their ids. Away and Night stay in the firmware; the schedule rules still switch them.

- **Selectors.** The mode is the profile ID, or the index into the gamma and offset tables; the
  labels are the profile names, `0.60` to `2.00` and `-20` to `+40`. No StartUpMode, OnMode or
  OnOff feature. `ChangeToMode` checks Manage on its path before it decodes anything
  (`UnsupportedAccess` otherwise, without effect), then the mode (`InvalidCommand` outside the
  table), stores the state and answers itself: `Success` when the value is stored and the set
  revised, `ResourceExhausted` without space, `Failure` for any other store error. The cluster
  declares Operate; Manage is the application's, a deviation accepted for the test vendor ID.
- **Switches.** `OnOff` mirrors the stored switch. Every path of the On/Off server that changes it
  (the commands, scenes, `OnWithTimedOff` and its expiry) is stored first, with the time mark of
  that moment, and refused if the store refuses; a path that does not change it stores nothing.
  `OnTime` and `OffWaitTime` are volatile. Scenes Management comes before Groups.
- **StartUpOnOff** on EP8 and EP9 is stored by the application: null or 0 to 2, `ConstraintError`
  for anything else. `OnOff`, `StartUpOnOff` and `CurrentMode` are created volatile: the On/Off
  server then applies no start-up behaviour of its own, and the SDK stores none of them.
- **A state that cannot be read** at boot is safe mode (below), on this boot already: nothing
  of the group was created, so there is no restart.

The build of the image with the MIIO extensions turns Scenes Management on and raises the endpoint limit to 13
(`tools/product_catalog.py`). esp-matter then sizes its group store for 48 groups per fabric (12
endpoints times the 4 CHIP requires at least), so the Matter storage admits two fabrics at their
worst case instead of four (`tools/nvs_sizing.py --ext`, [STORAGE_MAP.md](STORAGE_MAP.md));
typical fabrics are unchanged.

Limits of the pinned SDK's Groups, Scenes and fabric table, accepted without patches: a removed
group leaves its scenes stored, and they come back when the group is added again; a fabric
commissioned after the start has no row in `FabricSceneInfo` yet; read errors per fabric at the
start are only logged; a recall that changes `OnOff` invalidates the scene for every fabric,
the one that recalled it included.

## Safe mode (`main/autocurve_safe.h`, `main/matter_autocurve_check.cpp`)

The start of the group runs under a supervisor. If creating an endpoint fails, if the previous
start stopped while it was running, if the start has not finished after 60 s, or if the check
after `esp_matter::start` fails, the ESP32 restarts into **safe mode**, which lasts until the
power goes: the base node (EP0 to EP5) starts as before, endpoints 6 to 12 do not exist, the
profile state is neither read with effect nor written, and the host behaves as one that is not
eligible (H2: EP1 as before, no sets, no conditional commands). A reset without loss of power
keeps it; a power cut, a brownout or another image (an update to a fix) starts afresh.

- The decision lives in RTC memory (`autocurve_safe_rtc_t`: magic, the first 8 bytes of the
  image's ELF hash, the flags and a CRC). `STARTING` is set before the first endpoint of the group
  is created and cleared only once the check passed; finding it set at the next start is safe
  mode. A restart by anything else inside that window (seconds at the start of the boot) counts
  the same.
- The check after the start: `Server::Init` and the start of every endpoint succeeded, which the
  pinned esp-matter does not tell (`esp_matter::start` returns `ESP_OK` either way), so the patch
  `tools/sdk-patches/start-result.patch` records it for `esp_matter::chip_init_result()`
  ([SDK_INTEGRATION.md](SDK_INTEGRATION.md)). Then, through the data model provider the server
  uses, so as a client sees them: every endpoint 6 to 12 exists with exactly one device type and
  its revision, exactly its server clusters, in each cluster the global attributes, the
  attributes and accepted commands the table requires and the exact `FeatureMap`, and in the
  Descriptor its one tag.
- The table is `main/matter_autocurve_composition.h`. `tests/autocurve_composition_test.py`
  derives it from the data model of the pinned CHIP (Matter 1.6: the device type revisions, the
  server clusters each device type requires, the attributes and commands mandatory for the
  table's `FeatureMap` with those the device type adds); CI runs it against the installed SDK.
  The `FeatureMap` of Groups is GroupNames, which the server sets whatever the data model holds.
- A boot health trial counts the restart into safe mode like any other start.
- The switches (EP8, EP9) add On and Toggle to their On/Off cluster themselves: the legacy data
  model of the pinned esp-matter creates Off only and leaves the other two to its endpoint
  helpers, which these endpoints do not use. Without them the check failed at every start, and
  every unit ran in safe mode from the first restart. Found on a development board running the
  image; neither the host tests nor the emulator start the data model.

## Host states (`main/autocurve_sync.h`)

Classified by what the MCU answered to the probe of service 91, not by its firmware:

| State | Condition | The ESP32 | 36 | 37 | 38 | 39 |
|---|---|---|---|---|---|---|
| H0 | not probed yet, or armed and 91:2 not read yet | nothing on the wire | selection | null | 0 | 0 |
| H1 | plain MIIO: the probe of 91:1 failed (a stock MCU) | nothing of the curves | `0xFF` | null | 0 | 0 |
| H2 | armed, not eligible (91:2 without bit 2, curves) | nothing of the curves | `0xFF` | null | 0 | 0 |
| H3 | eligible, before the first CurveState | waits | selection | null | 1 | 0, or 3 after the requests |
| S2 | eligible, the MCU's curve inactive | sends the sets (they get Unsupported) | selection | null | 1 | 2, or 3 without CurveState |
| S3 | eligible, the MCU runs the curve | everything | selection | see below | see below | see below |

39 is 4 in any state while the store is degraded or the published state is not durable.

EP1 vendor attributes: 36 `CurveDesired` (bit 2 the set the contexts ask for, 0 auto and 1 sleep;
bits 0-1 that set's profile; bit 4 Away; bit 5 Night; `0xFF` in H1 and H2). 37 `CurveApplied`,
nullable: the same coding for the set in use on the MCU, from a CurveState at most 25 s old, when
its revision is the one confirmed in this session and the curve is the MCU's active row (power on,
Auto or Sleep, a nonzero ramp command); else null. 38 `CurvePending`: a set not confirmed, an
uncertain operation or a switch in progress. 39 `CurveError`: 0 none, 1 OutOfRange, 2 Unsupported,
3 no CurveState, 4 degraded or not durable; in that order of precedence after 4 and 3: the error
of the set 36 names, then the other's.

## Loading the sets

- At every eligible session, after the first CurveState and only once the Matter group has
  started, both sets are sent with SetCurve, even when the MCU already reports the same
  revision. A CurveState that comes before the group starts is kept and the loading follows the
  start. A fresh state gets its first revisions here, written before anything is sent; if that
  write fails nothing is sent.
- A set is confirmed by a CurveState of the session, after its ack, with the same revision and
  parameters. Without one 500 ms after the ack: GetCurveState.
- The first CurveState: GetCurveState after 2 s, again every 2 s, three times; then error 3 until
  one comes. An eligible session without CurveState for 25 s is reset.
- An ack or NACK counts only for its own send; a late answer to a withdrawn send or from another
  session is ignored. At most one unsent SetCurve per set; an edit replaces it, and one in flight
  ends before the next. Only the current revision is ever sent.
- Busy: again after 200 ms, five sends in all. Exhausted, a timeout, another NACK or a full queue
  make the operation uncertain: GetCurveState before anything else of the curve, then each set is
  confirmed from the snapshot or sent again.
- OutOfRange: error 1 on that set. Unsupported: error 2, sent again at the first CurveState with
  the curve active. A set's error clears with its confirmation.

## Switching between Auto and Sleep (`main/autocurve_switch.h`)

The contexts ask for Auto when Away is on, Sleep when Night is on and Away is off, and Auto
otherwise. Only in S3:

1. Only switch changes from Matter commands (scenes and OnWithTimedOff included) and the program
   can switch the mode. The recovery at boot and the StartUpOnOff policy change switches and sets
   without switching; boot and reconnect never switch; an interrupted switch is not resumed.
2. Switch changes merge until 300 ms of quiet. The final contexts are compared with those before
   the first change not yet served; equal (Away on and off) means nothing.
3. A switch leaves only while the purifier is on, in Auto or Sleep, with the external Auto
   inactive, and when the mode differs from the one asked for. It leaves as
   `SetModeIf(mode, expect_gen, set, rev, start = false)` with the MCU's generation from before the
   first unserved change, so an intent on the MCU since then (a panel press, even one that only
   reaffirms the mode) gets Stale and wins; a CurveState showing a new generation drops the
   pending change already. Stale or an unknown result: nothing more, never sent again.
4. It waits until both sets are confirmed with their current revisions; changes in the meantime
   merge into it.
5. A user intent, a profile edit or a recovery that changes a switch drops a switch not yet sent.
   One already sent is not withdrawn; intents follow it and the MCU applies them in order.
6. At most one switch in flight. Changes meanwhile merge into one pending change, evaluated after
   the read-back (the first CurveState after the ack) and after its own 300 ms.
7. A mode change reported with `last_mode_cause` 1 came from a context: it never starts the
   30-minute manual hold and never turns the external Auto off.
8. Outside S3 switch changes are saved and never switch the mode, not even once S3 is reached.

## On the link (`main/autocurve_link.h`)

`autocurve_link` joins the two pure modules to the MIIO engine's service 91
([MIIO_EXTENSIONS.md](MIIO_EXTENSIONS.md) section 6); it runs in the task of `main/mcu_port.c`,
under the port lock, once each turn of the port.

- **Capability.** The ESP32 reads 91:1 after every `model` line of the MCU; a version arms the
  extensions, an error leaves plain MIIO (H1). An armed MCU is eligible when 91:2 carries bit 2
  (curves); before 91:2 is read the state is H0, without it H2.
- **Requests.** SetCurve is a SET of 91:31 (`"set,rev,gamma_x100,offset,cap"`), SetModeIf of
  91:32, SetIfGen of 91:33; GetCurveState is a GET of 91:30, sent every 10 s while eligible
  besides the MCU's own `properties_changed 91 30`. They go into the MIIO queue beside the user's
  commands, one request in flight at a time, and are never retried by the engine: their callers
  retry. Their completion ids carry `MIOT_EXT_TAG`; a MIIO ticket never does. Each result goes
  back to the modules by tag with its code: -4004 is Busy, -4006 Stale, -4003 Unsupported, a
  timeout or another error makes the operation uncertain.
- **Generations.** Every arming is a new generation (a restart of the MCU, a new `model` line):
  a change of generation or of eligibility forgets everything in flight on both modules.
  CurveState is handed over once per report. 25 s without a CurveState while eligible probes the
  MCU again (`miot_uart_ext_restart`).
- **The Matter side.** The persistent state is shared: every read-change-commit of it in
  `matter_autocurve.cpp` holds the port lock, and the port's task stores the revisions it
  allocates through the same store. A profile or Custom edit sends the new revisions and drops a
  switch not yet sent; an OnOff change of EP8 or EP9 (commands, scenes, OnWithTimedOff and its
  expiry) is a switch change. The group's successful start allows the loading. Every power,
  mode, fan level or favourite command queued for the MCU, from EP1, MIIO, the external Auto or
  the program, is a user intent (`mcu_link_miio.c`). The external Auto's state is passed on each
  report cycle.
- **Rule 7.** A mode read back while a switch is in flight, or equal to the mode of the last
  CurveState with `last_mode_cause` 1, is not a manual change for the purifier automation: it
  neither starts the 30 minute hold nor ends the external Auto (`matter_autocurve::context_mode`).
  A panel press to another mode differs from the reported mode and stays manual.

## The curve writes on the wire

The rules the MCU applies to the writes of service 91
([MIIO_EXTENSIONS.md](MIIO_EXTENSIONS.md) section 5 gives their encoding). They hold only on an
MCU that reported bit 2 (curves) in 91:2. Elsewhere 91:31 and 91:32 answer -4003 and 91:30 is
never reported. The MIIO codes are those of MIIO_EXTENSIONS.md section 3: -4005 out of range, -4003
unsupported, -4006 stale, -4004 busy.

Parameters: `gamma_x100` 60–200, `offset` -20–40, `cap` 0–5 (5 = no cap). Sets: 0 Auto, 1 Sleep.
The checks run in the order given; the first failure decides. An MCU update in progress (-4004)
comes before all of them.

- **91:31, set curve** (`set,rev,gamma_x100,offset,cap`).
  - `rev` 0 or a parameter out of range: -4005.
  - No active curve: -4003.
  - Otherwise the set is replaced at once as a whole, and 91:30 is reported, even for an
    identical set.
- **91:32, set mode if** (`mode,expect_gen,require_set,require_rev,start`).
  - A pair other than (Auto, set 0) or (Sleep, set 1), or `require_rev` 0: -4005.
  - No active curve: -4003.
  - `mode_gen` ≠ `expect_gen`, or the set's `rev` ≠ `require_rev`: -4006.
  - With `start` 0, also power off, or a current mode other than Auto or Sleep: -4006.
  - With `start` 1, also power on: -4006.
  - Accepted with `start` 0: the mode changes, `mode_gen` does not, and `last_mode_cause` becomes 1.
  - Accepted with `start` 1: the mode is set, power goes on, and `mode_gen` adds 1.
- **GET of 91:30**: answered with the curve state (it was `GetCurveState`).
- **91:33, set if generation** (`expect_gen,power,mode`).
  - Both `-`: -4005.
  - `mode_gen` ≠ `expect_gen`: -4006.
  - Then the checks of a write of 2:2 and of 2:5.
  - Accepted: power, then mode, and `mode_gen` adds 1. It does not need an active curve.
- **Every accepted write of 2:2 and 2:5** adds 1 to `mode_gen` (wrapping). A mode written while
  the unit is off is kept and the unit stays off.

91:30 is reported at once once the extensions are armed, on any change of a field other than
the three running values, and after every accepted 91:31. It is never reported closer than
200 ms. `curve_target` and `ramp_cmd` are 0 outside the curve rows. The ESP32 reads 91:30 at
least every 10 s while a curve is active (section "On the link").

## EP1 attributes (`main/matter_autocurve.cpp`)

The vendor cluster `0xFFF20000` of EP1 gets eight attributes in the image with the MIIO extensions, created with the
group and absent in safe mode:

| ID | Name | Type | |
|---|---|---|---|
| 36 | `CurveDesired` | u8, RO | "Host states" |
| 37 | `CurveApplied` | u8 nullable, RO | "Host states" |
| 38 | `CurvePending` | bool, RO | "Host states" |
| 39 | `CurveError` | u8, RO | "Host states"; 4 while the store is degraded |
| 40-43 | `ContextRule0` to `3` | u32, RW | "Context rules" |

36 to 39 are computed from the link (`autocurve_link_attrs`) on each report cycle of EP1. A write
of 40 to 43 is checked for Manage before it is decoded (`UnsupportedAccess` otherwise, without
effect; the cluster declares Operate, as for the selectors), then validated (`ConstraintError`),
then committed (`ResourceExhausted` without space, `Failure` on another store error), and only
then published. Reads come from the published value, which is the stored one.

## FanMode Auto (`main/autocurve_start.h`)

In S3 Sleep is published as `FanMode = Auto`. A write of `FanMode = Auto`:

- on and in Sleep: stays in Sleep; it is an intent and drops a context switch not yet sent;
- on in another mode: Auto, sent explicitly even while a switch to Sleep is in flight;
- off: starts directly in the mode the contexts ask for: once that mode's set is confirmed, one
  atomic `SetModeIf(mode, gen, set, rev, start = true)` with the MCU generation seen at admission.
  A panel press or another intent that reaches the MCU first gives Stale and the purifier stays
  off. A newer intent or a profile edit drops a start not yet sent; without the set's confirmation
  the start is abandoned with the session;
- while another power or mode mutation of the user, an admitted start included, is not read
  back: Busy, without effect.

Outside S3: the behaviour of today (Sleep shows as `Low`).

On EP1 (`matter_autocurve::fan_auto`, `matter_runtime.cpp`): "another mutation not read back" is a
SET of 2:2 (power) or 2:5 (mode) still queued or waiting for its result in the MIIO engine
(`mcu_port_mutation_pending`). Before the first
CurveState of an S3 session the write is Busy. Auto from another mode goes out as on `main`
(`SetPower(on)` with mode Auto). While an admitted start is not read back, On/Off, Toggle, Mode
Select, Step and every Fan Control write on EP1 answer Busy. The start goes out from the port's task
once the set is confirmed in the session, with the revision current at that moment; a new session
abandons it, a profile edit or another intent (MIIO, the external Auto, the program) drops it
while it waits.

## Program actions (`autocurve_link_program`, `mcu_port_program`)

The schedule rules 16-19 stay as on `main` (the 30 minute hold, the door, fault and link checks).
Their power and mode action, in the image with the MIIO extensions:

- in S2 and S3: one SET of 91:33, `SetIfGen(expect_gen, power, mode)`, with the `mode_gen` of the last
  CurveState (the mode only when the rule turns the purifier on). A panel press in between gives
  Stale and wins. The result is not retried, whatever it is;
- otherwise the plain MIIO commands of `main`: power on with the mode, or power off;
- nothing is queued after the end of the rule's local minute. A request admitted before it may
  still leave up to 4 s later (the MIIO queue's expiry, `MIOT_RPC_MS`); nothing drops it unsent;
- the action is a user intent: a context switch not yet sent and a start not yet sent are dropped
  when it is queued.

Not yet: the external Auto a rule asks for is
enabled as on `main`, without waiting for the MCU's confirmation; a Busy action drops the
context switch instead of holding it until the end of the minute.

## Information (EP2)

**PM2.5 limits.** The image with the MIIO extensions takes PM2.5 up to 1000 ug/m3
(`PURIFIER_PM_MAX`, set in `main/CMakeLists.txt`): from the sensor bound over Matter
(`matter_binding.cpp`), for the publication and the classifiers (`purifier_model.c`) and as EP2's
`MaxMeasuredValue`. The MCU's own value comes over MIIO (`miot_map_3h.c`, 3:6): up to 1000 while the MCU is armed
on service 91, 0 to 600 otherwise (a stock MCU, or before the probe answered). Whatever the ESP32
gives Xiaomi's clients (LAN `get_properties`, the Cloud's property reports) stays in the stock
spec's 0 to 600: a larger reading is sent as 600. The MIIO-only image keeps 600 everywhere. Above the
limit the value is invalid and the attribute is not updated; a bound reading above it makes
`ExternalPM` null and the external Auto treats it as missing.

**Average Measurement.** In the image with the MIIO extensions the PM2.5 cluster of EP2 has the Average Measurement
feature: `AverageMeasuredValueWindow` = 60 and `AverageMeasuredValue` = `pm25_avg_x10 / 10`
from the CurveState (`matter_autocurve::pm_average`). Null without a mean, with a CurveState
older than 25 s, with a PM fault (the PM2.5 sample is invalid), in safe mode, and after a change
of generation or the loss of the link until the next CurveState.
