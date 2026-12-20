# Shared Wi-Fi broker

Matter Network Commissioning on endpoint 0, [Xiaomi BLE](XIAOMI_BLE.md) on
purifiers and [SoftAP](../robot/docs/SOFTAP.md) on MJSTG1 FULL all configure
one Wi-Fi station. The broker journals the last committed settings. LAN and
Cloud see a new Xiaomi enrollment only when the transaction commits.
See [setup paths](XIAOMI_BLE_WIFI_PLAN.md) for user-facing behavior.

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

The CHIP SDK patch coordinates fabric storage with the broker. General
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
Cross-partition writes can still be interrupted. Recovery depends on the
journal and the corresponding SDK marker being readable.

**Interrupted UpdateNOC follows the pinned SDK's policy of deleting the affected fabric.** It
does not restore the prior operational identity. Controllers may need to commission again.

## Boot migration, OTA and reset

On the first missing journal, bootstrap reads the existing station configuration and optional
factory Xiaomi enrollment; without an enrollment record it imports the stock firmware's settings
from `minvs` ([STORAGE_MAP.md](STORAGE_MAP.md), "What `minvs` holds"). Existing corrupt or unknown journals never fall back to factory data.
Legacy `wifi-ssid`/`wifi-pass` backups override a pending candidate during migration; incomplete
pairs without a durable journal and unrepresentable policy are rejected.

An OTA candidate keeps the legacy backup keys until validation so the
previous application can still recover. On purifiers [boot health](BOOT_HEALTH.md)
checks local services, MCU readback and reachability. With a saved network the
purifier needs an IPv4 address and a fabric, an open commissioning window
or the active LAN service. For a first installation that relies on LAN,
the device must have answered an authenticated request. With no saved
network, an update from a previously confirmed project image can pass
on local health alone. A first installation still requires reachability.
Cloud login is independent of that decision. See the [robot OTA guide](../robot/docs/RVC_OTA.md)
for MJSTG1.

After validation the driver deletes legacy keys and verifies their removal.
Commissioning waits during recovery and pending verification. An unconfirmed
purifier image with no bootable fallback can proceed because there is no
previous image to recover.

A factory reset removes saved Wi-Fi, Xiaomi UID, Cloud opt-in, BLE registration
and time offset. It replaces a LAN token **if one was present**, updating the
enrollment record before the journal. Region and radio country survive.
The empty journal prevents bootstrap from importing old settings again.
It also preserves any receipt needed for SDK cleanup. The local reset
leaves factory identity, eFuses and the [Matter onboarding record](FACTORY_DATA.md)
intact. It does not send an account removal request to Xiaomi Cloud.

## Shared Xiaomi enrollment

`xiaomi_enrollment.cpp` provides mutex-protected copied snapshots and epoch leases. A pause is
admitted only with no active operations; failed admission changes nothing. Publication requires
that pause and advances the epoch. LAN and Cloud authorize operations against that epoch.

LAN reloads the token, replay cache and MIIO time epoch when publication changes. Cloud closes the old session, cancels queued work and reloads the new
profile. Startup retries are idempotent. Factory DID/MAC checks remain in place;
UID/token/Cloud opt-in of the enrollment record are bootstrap inputs only when no journal
exists. A changed enrollment record does not override committed enrollment after bootstrap.

Mutable enrollment contains the UID, Cloud opt-in, region, GMT offset,
optional primary LAN token and optional 12-byte BLE registration. Matter
network changes preserve them. Factory identity and transient bind keys
stay outside the journal.

The [Matter administrator extension](MIIO_LAN_TOKEN_MATTER.md) reads the
committed token first. If the journal has no token, it reuses a saved
enrollment token or creates one if both stores lack it. Provisioning updates
the enrollment record and journal as needed before publishing the new
snapshot. A failed operation returns no credential. Normal reads preserve
the current token and do not enroll the device in Cloud.

Region and radio country are paired by [deployment_region.h](../main/deployment_region.h).
The default pair is **de** and **RO**. The platform rejects inconsistent
pairs and reads back the country applied at boot and on every change.
See [Cloud regions](XIAOMI_CLOUD.md#regions).

## Xiaomi set-up

[Xiaomi BLE](XIAOMI_BLE.md#wi-fi-provisioning) and the [robot hotspot](../robot/docs/SOFTAP.md)
share the [setup policy](../main/xiaomi_wifi_setup.h). The network, account
and time offset form one candidate. A recognized region selects its radio
country and enables Cloud. BLE also permits an unknown region, keeping the
existing radio policy with Cloud disabled. Only BLE supplies registration
material. Both transports preserve the LAN token.

The BLE driver accepts setup only without a saved network or fabric, while
the fail-safe is disarmed and no transaction, trial or legacy cleanup is
pending. It queues the request on the CHIP task. The exclusive Xiaomi lease
blocks concurrent Matter network edits, scans, connection requests and
CommissioningComplete. Revert cannot cancel a Xiaomi transaction.

The driver stops the station, applies and reads back the candidate, then
waits for association and an address. Address acquisition commits the
candidate and publishes enrollment (BLE status 2). A refused key (5), a
35-second association timeout (1) or cancellation rolls back the transaction.
Cloud readiness (3) follows separately.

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
other writers. It never erases NVS as error recovery. If no intact record survives,
startup stops rather than recreating credentials. See [storage sizing](STORAGE_MAP.md)
for the allocation model. Flash wear and concurrent writes can affect the
space available at runtime.

The [Matter storage guard](../main/matter_storage_guard.h) checks capacity at
CommissioningComplete for AddNOC and UpdateNOC. When capacity is insufficient,
the request fails before the broker records a decision. The fail-safe reverts
the operation.

## Reproducible SDK integration

Pins are ESP-IDF 6.0.3, ESP-Matter 1.6.1 and the exact CHIP commit in `sdk-versions.json`.
`tools/sdk-patches/wifi-broker.patch` modifies nine pinned CHIP files. `sdk-patches.json` records
before/after hashes. The installer checks the pinned commit, preflights the entire patch and
verifies readback; exact already-patched trees are accepted, unknown/partial edits are refused.
Setup/build apply the patch, and SDK contents are checked again after compilation. Source
manifests include the patch and its manifest. Unrelated SDK edits are not overwritten.

## Validation and limits

Run `./tools/run-host-tests.sh --sanitize --coverage`. The broker tests cover
interrupted writes, corruption, NVS capacity, readback failures, enrollment
leases, token persistence, network changes, rollback, migration and the
joint fabric decision. Radio and FabricTable storage use test doubles in
the host fixture. The SDK build checks patch integration separately.

Earlier hardware runs exercised Apple Home on a 3H and Xiaomi Home setup
on MJSTG1 FULL. Those results cover the tested builds and setup paths.
Physical flash failures and simultaneous radio workloads require separate
device testing. See [validation](VALIDATION.md).
