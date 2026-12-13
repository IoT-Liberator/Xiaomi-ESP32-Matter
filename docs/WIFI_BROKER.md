# Shared Wi-Fi broker — active integration, 0.7.0

The application now registers its own endpoint-0 Matter Network Commissioning driver,
restores WLAN through a durable journal, and publishes committed Xiaomi enrollment to LAN
and Cloud together. This is implemented and host-tested code, compiled into the ESP32 image.
On a real 3H (2026-12-11) Matter commissioning with Apple Home went through it. With `CONFIG_XIAOMI_BLE`, a phone authenticated over
Bluetooth LE can hand it a Wi-Fi set-up ("Xiaomi set-up" below, [XIAOMI_BLE.md](XIAOMI_BLE.md)).

## Runtime ownership

`wifi_broker_platform.cpp` owns the single IDF station from the CHIP task. Its early SDK hook
sets ApplicationControlled mode before the vendor reconnect path runs. Endpoint 0 registers
this driver instead of initializing the vendor Network Commissioning driver. IDF station
configuration uses RAM storage; the broker journal is the durable authority.

The driver supports scans, one saved network, Add/Update/Remove, connecting a saved SSID without
an Add command, retries and fail-safe rollback. Every credential change obtains an exclusive
lease and persists previous/candidate state before stopping the station. Configuration changes
wait for the actual station-stop event, then apply and read back the complete supported logical
policy before restarting. Fresh association and station-netif IP events establish readiness;
IP arriving before association cannot complete a request. IPv4 loss preserves IPv6 readiness.
Callbacks are cleared before invocation, timers are bounded, and uncertain storage or a failed
restore forces restart before an armed fail-safe can destroy possibly committed state.

Removing the active network retains the connection long enough to return CommissioningComplete.
The committed receipt and admission hold remain until delayed stop, empty configuration readback
and journal cleanup. An idle Revert is a no-op; busy enrollment admission leaves existing services
usable. Failed connections can be restaged without losing the original rollback snapshot.

## Joint Matter and WLAN decision

The pinned CHIP SDK is patched at its actual storage/finalization boundaries. General
Commissioning first performs its existing CASE/fabric authorization checks. The broker binds the
transaction to the exact generation, fabric index and AddNOC/UpdateNOC operation. FabricTable's
persistent commit marker includes that generation. Network-only commissioning records its own
operation without creating a fabric marker.

| Durable state at restart | Recovery |
|---|---|
| Prepared, matching marker | Restore previous WLAN; finish SDK fabric cleanup before clearing the broker receipt |
| Committed, matching marker | Restore candidate WLAN; preserve the committed fabric; check marker removal |
| Steady, no marker | Restore the committed snapshot |
| Corrupt, missing or mismatched joint context | Fail startup; retain available evidence |

The SDK stores its fabric data before the broker's durable decision. A checked decision disarms
the fail-safe before subsequent cleanup. Marker write/delete/readback, deferred fabric deletion
and event scheduling errors are checked. Ambiguous writes restart immediately; no event-loop
cleanup proceeds on an assumed outcome. Boot publication waits for the marker's checked removal.
This closes the previously unchecked post-event network commit path; it is not a claim of
flash-level atomicity across all power failures.

**Interrupted UpdateNOC follows the pinned SDK's policy of deleting the affected fabric.** It
does not restore the prior operational identity. Controllers may need to commission again.

## Boot migration, OTA and reset

On the first missing journal, bootstrap reads the existing station configuration and optional
factory Xiaomi enrollment; without an enrollment record it imports the stock firmware's settings
from `minvs` ([STORAGE_MAP.md](STORAGE_MAP.md), "What `minvs` holds"). Existing corrupt or unknown journals never fall back to factory data.
Legacy `wifi-ssid`/`wifi-pass` backups override a pending candidate during migration; incomplete
pairs without a durable journal and unrepresentable policy are rejected.

An OTA candidate retains both legacy backup keys while pending verification, so the old image
can still recover if rollback occurs. OTA acceptance requires UART health plus an atomic local
broker-ready signal: marker cleanup, restoration and the actual station-start event must finish.
It also requires that the unit can be reached ([BOOT_HEALTH.md](BOOT_HEALTH.md)): the station
associated with the configured network, with an IPv4 address
(`wifi_broker_station_addressed()`), and a fabric or the LAN service on it. The Internet is
unnecessary. After validation the driver deletes legacy keys with readback before allowing new
commissioning. Commissioning is blocked throughout pending OTA verification and recovery, with
one exception: an unconfirmed image that found nothing bootable in the other slot
(`boot_health_may_return()` is false) has no old image to keep records for, and is treated as
validated here.

A factory reset writes a tombstone without WLAN and without what the owner bound (account id,
Cloud switch, BLE registration, time offset) and with a new random LAN token, written to the
enrollment record first; it keeps region and radio country, and
retains matching receipt context for SDK cleanup. It does not tell the Xiaomi Cloud to unbind
the device. The tombstone prevents
old factory/bootstrap WLAN from reappearing. Full reset still inherits the SDK's cross-namespace
power-failure limitations. Immutable factory identity and eFuses are unchanged.

## Shared Xiaomi enrollment

`xiaomi_enrollment.cpp` provides mutex-protected copied snapshots and epoch leases. A pause is
admitted only with no active operations; failed admission changes nothing. Publication requires
that pause and advances the epoch. LAN and Cloud authorize operations against that epoch.

LAN reloads the token, replay cache and MIIO time epoch when publication changes. Cloud revokes
queued work, drains running UART work before changing identity, closes the old TLS session and
reloads the new profile. Startup retries are idempotent. Factory DID/MAC checks remain in place;
UID/token/Cloud opt-in of the enrollment record are bootstrap inputs only when no journal
exists. A changed enrollment record does not override committed enrollment after bootstrap.

Mutable enrollment contains UID, Cloud opt-in, region, GMT offset, optional LAN token and optional
12-byte BLE registration material. Matter changes preserve these fields. Factory DID/PSK/MAC and
transient bind keys are excluded. No account-bound flag is inferred from IP, Cloud login or
`miIO.bind_stat`; BLE authentication cannot be replaced with a synthetic success callback.
The only Xiaomi producer is the Bluetooth LE set-up below.
LAN-token continuity is preserved because the normal stock rotation transition is not established.
Cloud region and radio country are a pair from the table in `deployment_region.h`
([XIAOMI_CLOUD.md](XIAOMI_CLOUD.md), "Regions"); **de** with **RO** is the default. The table
is shared by the broker, radio adapter and OTS host. `RegionMismatch()` supplies a clear
policy diagnostic for a region outside the table and for a radio country that is not the
region's; the platform rejects both, and gives the radio the country of the state it applies
and reads it back, at broker boot and whenever the driver has another one. The enrollment
record's optional `region` is a bootstrap input like the others. The obsolete `xiaomi_cfg` regional writes have been removed; the broker journal is the
sole application persistence owner.

## Xiaomi set-up

`threeh_wifi_xiaomi_start()` takes a set-up the Bluetooth LE session completed
([XIAOMI_BLE.md](XIAOMI_BLE.md), "Wi-Fi provisioning") and queues it for the CHIP task, one at a
time. The driver admits it only on a unit with no network, no fabric, no armed fail-safe, no
transaction in progress, no image under trial and no legacy keys left to remove; a refusal says
nothing. The candidate is the committed state with the network, the account, the Cloud switch
on, the offset from UTC, the session's Bluetooth registration and, if the region is in the table,
the region and its radio country (a region outside the table leaves the Cloud off). The LAN token
is not touched.

The transaction takes the broker's lease with owner Xiaomi and runs the stages of a Matter
connect: stop, apply with readback, start, association, address. While it runs, Matter's
Add/Update/Remove, Connect, Scan and CommissioningComplete are refused, and Revert leaves it
alone. A disconnection that says the access point refused the key ends it with status 5; any
other is retried until 35 s pass, then status 1. Either, and a cancel from the phone, roll back
through `BeginRollback()` and the same restore as Matter's. An address decides and finishes the
commit at once and publishes the enrollment (status 2): nothing else could confirm it.

## Journal and storage

One 512-byte `state` blob resides in namespace `wifi_broker` in the partition the storage map
gives (`main/storage_map.h`, [STORAGE_MAP.md](STORAGE_MAP.md)): the range registered at
start-up below `minvs` (`devrec`, offset `0x3F3000`, size `0x5000`), together with the factory
and enrollment records. Schema 2 uses `WBRK`, phase/owner, uint64 generation,
previous/candidate snapshots at offsets 16/179 (163 bytes each), operation/index at 342/343,
zero padding and CRC32/IEEE at 508. Unknown schema, invalid lengths/policy, noncanonical tails and
corrupt records are rejected. CRC detects corruption; it provides neither authentication nor
encryption. Existing NVS confidentiality policy remains unchanged.

Supported station policy includes channel/BSSID, scan/sort, RSSI/auth threshold, PMF, SAE PWE,
retry count and listen interval. Unsupported nonzero IDF fields are rejected rather than lost.
Embedded-NUL SSIDs cannot round-trip through the IDF representation and are rejected.

The production NVS adapter checks at least 146 available entries before writing, then checks
open/set/commit and exact reopened readback. Capacity preflight is not a reservation against
other writers. It never erases NVS as error recovery. Multi-page blob cleanup, wear, garbage
collection and real power-cut behavior remain unqualified. If no intact record survives,
startup blocks but cannot reconstruct lost credentials. Actual free entries remain unmeasured;
the model in [STORAGE_MAP.md](STORAGE_MAP.md) expects the 146-entry floor to be met with 294
entries to spare.

The driver also refuses to bind an AddNOC or UpdateNOC at
CommissioningComplete when Matter's storage does not show room for the commit
(`main/matter_storage_guard.h`); the request fails before the broker records anything and the
fail-safe reverts it. "Pending OTA verification" below and above means the
application's own trial of a new image ([BOOT_HEALTH.md](BOOT_HEALTH.md)).

## Reproducible SDK integration

Pins are ESP-IDF 6.0.3, ESP-Matter 1.6.1 and the exact CHIP commit in `sdk-versions.json`.
`tools/sdk-patches/wifi-broker.patch` modifies nine pinned CHIP files. `sdk-patches.json` records
before/after hashes. The installer checks the pinned commit, preflights the entire patch and
verifies readback; exact already-patched trees are accepted, unknown/partial edits are refused.
Setup/build apply the patch, and SDK contents are checked again after compilation. Source
manifests include the patch and its manifest. Unrelated SDK edits are not overwritten.

## Validation and limits

Run `./tools/run-host-tests.sh --sanitize --coverage`. The broker-specific runner executes:

- Core: eight groups, 42 interruption prefixes, 24 uncertain-write outcomes and 4,096 single-bit
  corruption cases, plus malformed but checksummed records.
- NVS: three groups executing the production adapter against a fake NVS API, including
  missing/corrupt storage, capacity, commit/readback errors and handle closure.
- Platform: ten groups executing the production driver with a fake SDK/radio, including
  same-SSID password change, saved-network connect, stale IP, IPv6, timeout, removal, reboot,
  migration, OTA readiness, 15 joint decision boundaries and two uncertain decisions.
- Enrollment: concurrent leases, busy admission, stale epochs and publication constraints.

SDK FabricTable storage is simulated in the joint host fixture; the SDK patch is source-reviewed
and compiled, not executed by that fixture. Four installer tests exercise the real patch tool.
Three actual-rsync tests protect incremental builds against stale-object reuse after backdated
source edits. Final images, coverage, linked symbols and two bounded reviews are recorded in
[VALIDATION.md](VALIDATION.md). Local compiler frames do not establish cumulative stack or heap
headroom. Phone interoperability, NVS capacity, physical power cuts, backend acceptance and
combined Matter/TLS/BLE/OTA resource use require later device tests.
