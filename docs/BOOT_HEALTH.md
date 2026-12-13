# Boot health check

How a newly installed image earns its place, and how the unit gets back to the previous
application when it does not. Implemented and tested on the host; nothing here has run on a
device.

The bootloader on a unit is the manufacturer's, and nothing is known about what it does with an
image that fails. So the application gives a failed image up itself: `main/boot_health.h` is the
interface `app_main()` uses, `main/boot_health.c` binds the state machine of
`main/boot_health_core.c` to the unit, and every image contains it. `tools/verify-firmware.py`
requires six functions of the check in the linker map. There is no other mechanism: this
project builds no bootloader that a unit runs ([DECISIONS.md](DECISIONS.md)).

## What is assumed of the stock bootloader

One rule, and nothing else: **it starts the application slot named by the otadata entry with the
highest sequence number whose CRC is right** (slot = (sequence - 1) mod 2). That is how every
ESP-IDF bootloader has selected a slot, and the stock firmware's own updates depend on it. Not
assumed: that it looks at the state field of an entry, that it counts boots, that it falls back
to the other slot when an image does not verify or crashes.

`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` is set in the image, although the bootloader it
configures is not the one on a unit. Its effect in the application is that the image's own
updaters write the state "new" into the entry they create. A bootloader that implements ESP-IDF's
rollback turns that into "pending verify" and drops the image at the next reset unless the
application marks it valid; the check does that when it confirms an image and finds that state
(it writes nothing otherwise). So if the stock bootloader does implement rollback, it acts first,
on the second start; if it does not, the state field is never read by anything. The bootloader a
build produces is such a one: a development board flashed by cable
([STORAGE_MAP.md](STORAGE_MAP.md)) behaves that way.

## Confirmed: working and reachable

An image is confirmed when two things are true in one start: the unit works, and its owner
still has a way to manage it without a cable. The second exists because of one rule of the
owner's: no failure may need a serial cable. A unit whose image works and which nobody can talk
to has exactly that failure once the previous application is no longer selected.

### Working

The unit works ([WIFI_BROKER.md](WIFI_BROKER.md), "Boot migration, OTA and reset"), all of it
local:

- the Matter stack started (which needs the storage and the factory record);
- the Wi-Fi broker finished its start-up: fabric marker cleaned up, network configuration
  restored, the station actually started (`wifi_broker_boot_ready()`);
- the UART to the MCU answered a readback with power (`2:2`) and mode (`2:5`) and is not
  desynchronised (`mcu_link_readback_healthy()`, `!mcu_link_desynchronized()`). This is the
  product's function: an image that cannot talk to the purifier is not worth keeping, whatever
  else works. A sensor the MCU cannot read (PM2.5, temperature, humidity answered with an error
  code) is that property's error, not a reason to give the unit back.

Not part of it: the identity record (`ota_identity`) that this firmware's updaters write before
they select a slot. The first installation is made by the manufacturer's updater, which writes
none, and a record left by an earlier update would not match a later installation made that way.
The record that names the confirmed image (below) binds the confirmation to the image that
earned it.

Deadline: 60 seconds per start, counted in seconds of the main loop.

### Reachable

The rule is `boot_health_core_missing()` in `main/boot_health_core.c`; `app_main()` gives it
what the start has shown, once a second.

1. **An address.** The station is associated with the network it is configured for and has an
   IPv4 address (`wifi_broker_station_addressed()`). Association shows that the access point is
   there and took the password; the address, that traffic passes both ways. Association alone
   is not enough, and neither is an IPv6 link-local address, which a station gives itself.
2. **Somebody to talk to on it**, one of:
   - **a Matter fabric** (`matter_lifecycle_commissioned()`): its administrators reach the
     unit over the network, and can change the network and open a commissioning window;
   - **an open commissioning window** on a unit without a fabric
     (`matter_lifecycle_window_open()`, advertised on the network and, where it is held, over
     Bluetooth LE): a commissioner can reach it, and being commissioned is how it gets
     administrators. Owner's decision of 2026-12-09, after the Dormitor bench: a unit
     commissioned right after an update met a refused ArmFailSafe for as long as the image was
     on trial. Units with a fabric, and the LAN path below, keep their rules;
   - **the MIIO LAN service**, running with the unit's identity and token
     (`xiaomi_lan_serving()`), **and the holder of the token heard from**: either a request
     made with the token was answered in this start (`xiaomi_lan_answered()`), or the previous
     slot holds the image that the record names as confirmed. That image passed this rule with
     the same token, so an update of this firmware does not wait for anybody to ask.

Not counted:

- **A fabric without an address.** A commissioned Wi-Fi unit that has lost its network does not
  advertise over BLE. A window can be opened at the unit ([LIFECYCLE_RECOVERY.md](LIFECYCLE_RECOVERY.md)),
  but commissioning through it needs the unit's code, which can only be read over the LAN.
- **The Xiaomi Cloud session.** It cannot read the Matter code and is not a way to the unit
  that this project controls.

What is missing is reported as one of three words, also to the owner (`boot` in `miIO.info`,
[MIIO_LAN.md](MIIO_LAN.md)): `local` (the unit does not work yet), `network` (no address, or
an address with neither a fabric nor the LAN service), `request` (on the network with the LAN
service; no request with the token was answered yet). `confirming` means that nothing is
missing and the confirmation has not succeeded: the bootloader could not be told that the image
works, or the record could not be written and read back. The owner is told `confirmed` only once
it has; a confirmation held in RTC memory alone lasts for the current start only and is reported
as `trial-confirming`.

Deadline: 300 seconds per start for a unit that works. A start that reaches it without being
reachable is counted and ends like a start that did not work: restart, and after the third,
the previous slot. A unit **without a configured network** cannot get an address in a start
(commissioning is held off during a trial). On an update of this firmware (the previous slot
holds the confirmed image) it is judged on working alone and confirmed as soon as it works: its
owner sets it up when they choose. Over anything else, the stock firmware on a first
installation above all, its start ends at the 60 seconds and after the third the unit goes back:
a first installation whose import of the stock settings found nothing would otherwise keep an
image nobody can reach or commission ([DECISIONS.md](DECISIONS.md), 2026-12-08).

| Unit | Outcome |
|---|---|
| First installation where the stock settings give no network and no LAN identity (issue #24) | three starts of 60 s, then the stock firmware again |
| Update of this firmware, or a factory reset during its trial, with no network configured | confirmed as soon as it works; set up when the owner chooses |
| First installation, network and identity present, a LAN client asking | confirmed by the first request it makes |
| First installation, network configured but wrong or gone, or a token nobody holds | the stock firmware again after three starts of 300 s |
| Update of this firmware, the network away for less than 15 minutes | confirmed in the start in which the network is back |
| Update of this firmware that cannot get an address or lost the LAN service and has no fabric | the previous image after three starts of 300 s |

The windows are a decision with figures behind it: [DECISIONS.md](DECISIONS.md).

**The first start has to make the unit's factory record** ([FACTORY_DATA.md](FACTORY_DATA.md)):
a unit that comes from the manufacturer's firmware has none, and Matter does not start without
one. `matter_runtime_start()` therefore begins with the record step: with the radio still off it
switches the SAR ADC entropy source on, draws the record, computes the verifier, writes and reads
back the record, checks what the stack will read, and switches the source off; only then are the
stack and the radio started. Consequences for the check:

- The step runs before the main loop, so the time it takes (bounded at well under two seconds,
  unmeasured) is not part of the 60 seconds. A slow first start is not a failed one.
- It cannot get a bad image confirmed: confirmation still needs Matter running, the broker's
  start-up, the MCU readback and a reachable unit.
- If the record cannot be made (no entropy source, storage failing, a record of a format the
  image does not understand), Matter does not start, the image is never healthy and it hands the
  unit back after three starts.
- A fault during the step costs one start. A power cut before the record's one atomic write
  leaves no record, and the next start draws one; a cut after it leaves the record, and the next
  start completes the derived keys. In neither case is a second record drawn.
- A record drawn by an image that is later given up stays in the device records, which the
  manufacturer's application does not know about, and is used again by the next installation.

## What the image can know about how it was installed

Nothing reliable. It can read the otadata entry of its slot, whose state field holds whatever
the updater left there: this firmware's updaters write "new"; the stock updater, an older
ESP-IDF, rewrites the 32-byte entry without knowing that field, so the bytes are whatever the
sector held before (erased flash on a fresh unit, but "valid" if an earlier image of ours was
confirmed through a rollback-aware bootloader in that entry). It can see whether its own records
exist. It cannot see who wrote the image.

So the image does not try to know. **An image is on trial unless a record names it as
confirmed**, where "it" is the first 8 bytes of the image's ELF SHA-256 (the application
descriptor's `app_elf_sha256`). No record, a record for another image, a damaged record, storage
that cannot be read: on trial. That default covers the first installation from the stock
firmware, an update by Matter OTA, an update by the local signed OTA and an image flashed by
cable, with no step that an installation tool has to perform and could omit. Both of this firmware's
updaters therefore go through the same mechanism without any change to them: the image they
install is not the confirmed one.

"Previous slot" is the other OTA slot (`esp_ota_get_next_update_partition()`; the table has two).
On a first installation it holds the stock application. Nothing writes to it while the image is
on trial: updates are refused during a trial (the maintenance exclusion that already covers
pending updates), and the check itself only reads it.

## Where the state lives

| State | Where | Why |
|---|---|---|
| Which image is confirmed; which image is on trial and how many starts it has had | one 28-byte record, CRC-protected, in NVS: namespace `boot_health`, key `state`, in the system partition `nvs` | It survives power cuts. `nvs` is shared by every image on the unit and is not the storage a trial image sets up for itself (Matter's partition and the device records): a trial image that mishandles those does not lose the count. NVS replaces a value by writing the new copy first, so a power cut leaves the old record or the new one |
| The same count, and "confirmed", for the running image; which image last gave the unit back | a 28-byte structure in RTC memory (`RTC_NOINIT_ATTR`), CRC-protected | It can be updated as the first statement of `app_main()`, before the flash driver, NVS or anything else that can fail has been used, so a crash loop is counted even when storage never comes up. It survives every reset; it is lost with power, which is why it is not the only store |
| Which slot the bootloader starts | `otadata`, in the format the bootloader reads | It is the only thing the bootloader looks at |

The count that decides is the higher of the two, and each start is written to both before
start-up continues, so the record is in place before the step it guards (running the image
further) and not after it.

Rejected: **the state field of `otadata` as the trial flag.** The ESP-IDF API can only set it to
"valid", to "invalid" (and only when it finds the other image valid by its own check, see below)
or, through `esp_ota_set_boot_partition()`, to "new"; it cannot count; and the stock updater can
carry a "valid" over to an image that never earned it. **RTC memory alone**: lost with power.
**A record in the device-record range or in Matter's partition**: those are the partitions a
trial image initialises, and the range is erased at its first use.

## The state machine

1. **Start** (`boot_health_begin()`, first statement of `app_main()`): if RTC memory does not say
   that this image is confirmed, count the start there. More than three: go to 4.
2. **Storage ready** (`boot_health_storage_ready()`, right after the system partition is
   initialised): read the record. It names this image as confirmed: not on trial, done. Otherwise
   the image is on trial: the count becomes the higher of record + 1 and RTC, is written to both,
   and if it is more than three: go to 4.
3. **Trial**: updates and commissioning are held off. Working and reachable inside the
   deadlines: mark the image valid for the bootloader if its entry is "pending verify", then
   write the record naming this image as confirmed; the trial is over. Not working at 60 s, not
   reachable at 300 s (at 60 s without a configured network, except on an update of this
   firmware, which is confirmed on working), or the UART cannot be set up: with
   fewer than three starts counted, restart; with three, go to 4.
4. **Give the unit back**: only if the image in the previous slot is not the one that last gave
   the unit to this image, and is bootable (next section). Then: set the count to zero in the
   record and in RTC memory and note this image as the one that gave back; write one otadata
   sector so that the bootloader starts the previous slot; read it back; restart.
5. **Stay**: if 4 is not possible, the image keeps running unconfirmed ("kept"). It still
   becomes confirmed when it is working and reachable later, without a deadline, and updates
   are admitted again, because an update is the way out. Every later start goes through 1 to 4
   again. Commissioning depends on why the image stays:
   - the previous slot holds **nothing bootable** (a one-slot table, or an empty or damaged
     other slot): this is known when the record is read, at the first start, not at the
     third deadline (2026-12-09, Dormitor bench: three restarts and fifteen minutes of refused
     ArmFailSafe on a one-slot table). The image stays from that start on, is never restarted at
     a deadline, and commissioning is admitted. It was held off
     so that the other image would still find records it can read, and there is no other
     image. It has to be admitted: a unit without a network becomes reachable by being
     commissioned and by nothing else, so the image could otherwise never be confirmed;
   - the previous slot holds **the image that gave the unit to this one**, or the selection
     could not be written: commissioning stays held off, because a later loss of power can
     still hand the unit over.

A trial image therefore runs to a deadline at most three times; a fourth start is not run past
step 1 or 2.

Every restart of the check is preceded by a warning that names the missing check (local, network
or request) and the start: "Not healthy: network check missing at start 1 of 3; restarting", and
at the last one "Not healthy after 3 starts (network check missing): starting the other slot".
When the way back is taken at step 1 or 2 the reason belongs to an earlier start and is not named.

An image that is **confirmed is not judged again**. Nothing above runs for it: it is not
counted, the rule is not evaluated, and no loss of the network, of the fabric or of the LAN
service makes it give the unit back.

### Bootable

`esp_ota_set_boot_partition()` and `esp_ota_mark_app_invalid_rollback()` cannot be used to go
back: with signed updates (`CONFIG_SECURE_SIGNED_ON_UPDATE`) both verify the target image with
this project's key (`esp_image_verify()`), which the stock application does not carry, and
refuse. The check therefore verifies the previous slot itself (`boot_image_bootable()`), with the
tests the ESP-IDF bootloader applies before it starts an image, less the signature: the header
magic, the chip identifier, one to sixteen segments, every segment length a multiple of four and
inside the slot, the XOR checksum over the segment data, and the appended SHA-256 digest when the
header announces one (the whole slot is hashed, about a second). Not checked: the chip revision
limits and the load addresses, which the bootloader checks while loading; whether the stock
bootloader applies the same tests; whether the image works. For one of this project's images the
signature was verified when the image was installed.

### Selecting the slot

`otadata` has one 32-byte entry at the start of each of its two sectors. The check keeps the
sector whose entry makes the running slot start and rewrites the other one, with the next
sequence number that maps to the previous slot, a CRC, and the state field left as erased flash
("undefined": no bootloader treats such an entry specially). Erase, write 32 bytes, read both
entries back. At every point of that sequence the entries select either the running slot or the
previous one: `tests/boot_health_test.c` checks this for 10,800 combinations of sequence numbers,
states and damaged entries, under the plain rule and under the rule of a current ESP-IDF
bootloader (which also skips entries marked invalid or aborted), after the erase, after a torn
write and after the complete write. The two flash calls are the second exception of the storage
access lint, matched argument by argument ([STORAGE_MAP.md](STORAGE_MAP.md)).

## Back to the other image on request

`boot.select_other` ([MIIO_LAN.md](MIIO_LAN.md)) lets the owner start the other slot's image: the stock firmware after a
first installation, or this project's previous image after an update. The selection is the
otadata write of "Selecting the slot" above (`boot_health_core_leave()`), followed by a restart
four seconds after the answer. Nothing is erased.

**When it is refused**, and why:

- **During a trial, and for a kept image.** During a trial the check owns the way back. It
  counts every start and returns the unit by itself when the image cannot be reached. A kept
  image has nothing worth going to (nothing bootable, or the image that already failed).
- **When the other slot holds nothing bootable** (`boot_image_bootable()`): the bootloader would
  find nothing to start.
- **When the other slot holds an image of the other kind.** The caller names what they expect
  (`stock` or `previous`), and the project name in the other image's descriptor must agree. A
  request meant for the stock firmware never lands on an older image of this project, and the
  reverse.
- **When another project's image is not the one recorded as the stock firmware**, unless the
  caller adds `"force": true`. The first start of this project's firmware (on trial, with nothing
  confirmed yet) records the identifier of the bootable image beside it, the one the unit ran
  before, as `stock` in the `boot_health` namespace. An image that does not match it, or a unit
  where nothing was recorded (installed by cable, or from an image older than this record), is
  "unknown".
- **While an update or an MCU job runs.** A job would be cut in the middle, and an application
  update writes the very slot in question.
- **When no restart can be admitted** (the lifecycle rules of
  [LIFECYCLE_RECOVERY.md](LIFECYCLE_RECOVERY.md)). The restart is admitted before otadata is
  written, so a selection never waits for a restart that does not come.

**Reachability.** The rule of this page is that no image is selected unless it can bring the
unit back on the network without a cable. For the two cases:

| Other slot | What makes the unit reachable again |
|---|---|
| An image of this project | The record names the running image as confirmed, so the other image starts **on trial**. It goes through "Confirmed: working and reachable" like any update, including the rule that it need not wait for a request because the slot it came from holds the confirmed image. Unreachable for three starts, it gives the unit back to the image that sent it, which is still confirmed. `tests/boot_health_test.c` runs both outcomes |
| The stock firmware | Nothing of this project runs any more, so nothing watches it. It is admitted for three reasons. It is the image the unit ran, on the owner's network, before the installation. The checks above find it intact, as the installation left it. And it keeps its own records (`minvs`, below), which no image of this project writes. It keeps its Wi-Fi settings in `minvs` too ([STORAGE_MAP.md](STORAGE_MAP.md)), so it comes back with the network it had at the installation; this is **not verified** on a unit. If it does not come back, the stock firmware's own setup procedure or a serial cable is the way back. The installer says so before it sends anything |

Selecting the stock firmware also removes the confirmation from the record. Without that, a later
installation of the same image from the stock firmware would find itself confirmed and skip its
trial. The removal is written after otadata. If it is lost to a power cut, the only effect is
that such a later installation is not judged.

**What the stock firmware finds afterwards.** These statements come from this repository's
documents ([STORAGE_MAP.md](STORAGE_MAP.md)), not from a stock unit:

| Records | Where | What the stock firmware is known to do with them |
|---|---|---|
| The manufacturer's own records (identity, keys) | `minvs` | Never written or opened by this project; it finds them as it left them |
| The Xiaomi enrollment record of this project | `devrec`, the range between `coredump` and `minvs` that the stock table leaves unallocated | Not in any partition of the stock table. In an emulator it was left untouched over 11 starts of the stock firmware ([STORAGE_MAP.md](STORAGE_MAP.md), "Return to the stock firmware, emulated") |
| Matter's storage | `coredump` | The stock table names it as the core dump partition. In an emulator the stock firmware left it alone at a start, and wrote a core dump over its first three sectors when it panicked: the Matter storage there is lost with any crash of the stock firmware ([STORAGE_MAP.md](STORAGE_MAP.md), "Return to the stock firmware, emulated") |
| The factory record (`chip-factory`), the Wi-Fi broker journal | `devrec` | As for the enrollment record |
| The MCU image store | `mimcu` | Labelled as this store's and never mistaken for the manufacturer's content by this firmware. The stock firmware left it untouched at its starts in an emulator; what it does with it when the MCU asks for an update is **unverified** |
| The system namespaces of this project, among them this record | `nvs`, shared with the stock firmware | The stock firmware cannot read the newer NVS format version and erases the whole partition at its first start: our namespaces there, this record among them, are gone (emulated; [STORAGE_MAP.md](STORAGE_MAP.md)) |

Since nothing is erased, an installation of this project from the stock firmware later finds the
same enrollment record, factory record and Matter storage, provided the stock firmware left them
alone. The Matter controllers' fabrics are still in that storage, but no controller can reach the
unit while it runs the stock firmware.

## Failures of the mechanism itself

| Failure | What happens |
|---|---|
| Crash, watchdog reset or brown-out before the health check | Each start was counted in step 1 or 2 before the failure; the fourth start gives the unit back |
| The health check never completes (the image hangs short of working) | The 60 s deadline restarts it; third time, the unit is given back |
| The image works, a network is configured and the unit cannot be reached | The 300 s deadline restarts it; third time, the unit is given back |
| The image works and no network is configured | Update of this firmware: confirmed, there is nothing to reach the unit through yet. Anything else: the 60 s deadline restarts it; third time, the unit is given back |
| The network returns during the second or third start | The image is confirmed in that start: the wait for the network spans the starts, 15 minutes in all |
| Power is lost three times while a working image waits for its network | Each start was counted in the record; the fourth gives the unit back although the image was good. The update has to be repeated |
| Power cut at any write | The record is the old or the new one; otadata selects the running or the previous slot. A cut between clearing the count and completing the selection costs one more round of three starts |
| Power cut at every start, storage working | The record carries the count |
| The record is damaged, cannot be read or cannot be written | Treated as "not confirmed"; the count in RTC memory decides, and a healthy image is confirmed in RTC memory and again after the next power cycle |
| Storage cannot be initialised at all (`storage_map_init_system()` fails and the start aborts) | Counted in RTC memory; the fourth start gives the unit back before storage is touched |
| The previous slot holds nothing bootable, or cannot be read | The image stays (step 5); otadata is not written |
| otadata cannot be written, or does not read back as selecting the previous slot | The image stays on trial, not "kept": updates and commissioning stay held off, the count stays above the limit, and the selection is tried again every 300 seconds and at the next start. The log says "Selected the other application slot" only after the read-back |
| A bootloader that tracks first boots cannot be told that the image works (`esp_ota_mark_app_valid_cancel_rollback()` fails, or the state does not read back as valid) | The image is not confirmed: the record is not written, and the image is judged like one that never became healthy |
| `boot.select_other` towards the stock firmware, and the cleared confirmation cannot be written and read back | Refused; otadata is not written. A selection that fails after the clearing writes the confirmation back |
| Both images fail and neither can know that it was confirmed | The first gives the unit back once; the second finds that the other slot holds the image that gave back, and stays. The unit does not alternate, and otadata is written once |
| The same image is installed again after it gave the unit back | Its count was cleared when it gave back: it gets three starts again |

Each row is a scenario of `tests/boot_health_test.c`, which runs the firmware's `app_main()` and
`boot_health.c` on a model unit (two slots, otadata, the record, RTC memory, a bootloader
with the one rule, and the unit's factory record, which a first installation has to draw before
the radio and the stack start). The scenarios "first installation, healthy", "first installation,
no factory record possible", "first installation, never healthy", "crash loop", "storage
unusable" and "update from a confirmed image" are repeated with
one fault, a reset and a loss of power in turn, at every flash write, every half-written entry,
every record write, both writes of the factory record step and every second of the start. So
are "first installation, working and unreachable" in its three forms (no configured network, no
address, no request) and "update that cannot be reached". More than 7,000 fault points in all.
The rule itself is checked for all 128 combinations of what a start can show, each with its
deadline. After every start the test
requires that the selected slot holds a bootable image and that the bytes of the stock
application are unchanged.

## What an application cannot cover

- **An image that fails before `app_main()`**: in the second-stage start-up, in a constructor, or
  because the bootloader cannot load it. Nothing of ours has run, nothing is counted. Whether the
  unit recovers depends on the stock bootloader falling back to the other slot by itself, which
  is **unverified**.
- **An image the bootloader refuses** (bad checksum after a damaged download, an image format it
  does not accept): the same.
- **Storage that cannot be initialised and a loss of power before every fourth start**: the count
  in RTC memory starts again each time and no record can be kept. The test pins this case as it
  is: the image is never given up.
- **RTC memory that does not survive resets on this board, or a bootloader that clears it**: the
  count then lives in the record alone, which needs working storage. Unverified.
- **A stock application that no longer works after our image ran**: the check verifies that it is
  intact, not that it starts with what our image left in `nvs`, `coredump` and the range below
  `minvs`. Unverified.
- **A wrong but healthy image**: the check asks whether the unit works, not whether the image is
  the intended one. Updates by this firmware are signed and versioned before they are selected;
  a first installation is whatever the stock updater accepted.
- **Hardware faults that make every image unhealthy** (for example a dead UART to the MCU at the
  time of a first installation): the image gives the unit back, as it should; an image that was
  confirmed earlier is not on trial and is kept.
- **A confirmed image whose network goes away for good** (a new router, a changed password).
  The check does not act on a confirmed image. The way back to the unit is then a window opened
  at the unit and the Matter code, which the owner has to have kept.
- **An address on a network that isolates its clients, with an update of this firmware.** A
  first installation is safe from it, because it waits for a request; an update is confirmed on
  the address and the running LAN service, without one.
- **A fabric whose administrators are gone.** A fabric and an address count as reachable.

## On hardware

On two real 3H units (2026-12-11): the installation from the stock firmware and updates over the
LAN started on the stock bootloader from the entry written this way and were confirmed by this
check, and a return to the stock firmware on request worked. Not recorded: how long a unit takes
to get its address after a start, RTC memory across the bootloader's resets, the time the hash of
a slot takes, and what the stock firmware does with the records listed above after a return. The
hardware campaign of the installation plan has to cover each row of the two tables above with
power cuts.
