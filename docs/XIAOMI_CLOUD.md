# Experimental Xiaomi Cloud OTS — 0.7.0 integration

This version implements a device-side OTS connection to the server of the region the unit's
enrollment names (five regions, Germany by default; "Regions" below),
using the Wi-Fi connection provisioned by Matter. It includes login, metadata, correlated
GET/SET RPCs and property updates. It has been tested with synthetic peers and built for ESP32;
no Xiaomi backend session, phone enrollment or physical purifier test has been performed.

## Implemented behavior

- Connect to `<region>.ots.io.mi.com:443` ("Regions"; `de.ots.io.mi.com` by default) after
  station IPv4 and valid shared time are available.
  TLS 1.2 verifies the embedded public Mijia Root and the stock TLS name `Mijia Cloud`.
  The offer uses the four certificate-authenticated ECDHE-ECDSA suites present in stock.
  PSK-only TLS and remote UDP/OTU fallback are not implemented. ESP-TLS treats its PSK
  configuration as an alternative to CA verification; this implementation retains CA verification.
- Parse the TLS byte stream into bounded OTS records, including split/coalesced reads.
  Maximum record is 2047 bytes, including the 8-byte header. Reject malformed headers,
  invalid message types and oversized input without attempting stream resynchronization.
- Send the length-prefixed model login. Handle the normal success acknowledgement or suite-1
  challenge, sign the reconstructed 64-byte transcript through the private identity module,
  and serialize numeric DID64 exactly. The transcript is 32 zero bytes followed by a 32-byte,
  zero-padded printable ASCII challenge. Current-backend acceptance remains unverified.
- Send `_otc.info` initially and every 30 minutes, with actual firmware version, heap figure,
  model, UID64, LAN token, uptime and protocol metadata. The LAN token only enters the
  certificate-verified Cloud connection; it is not logged or returned by discovery.
  `xiaomi_cloud_online()` means login and metadata were acknowledged, not proof of account
  binding or full Xiaomi Home compatibility.
- Schedule keepalive requests at 16-second intervals with a 45-second pending-ACK limit.
  Sync uses 16-byte messages, 60-second scheduling and a 10-second pending-ACK limit.
  This is a bounded replacement policy, not a reproduction of stock's adaptive timers.
  The sync response's second uint64 is retained as a Cloud-local time estimate; it does not
  overwrite Matter/SNTP time. This version accepts exactly 16-byte sync ACK bodies.
- Route authenticated Cloud commands through the same validated MIIO dispatcher and UART
  completion path as LAN. A separate worker waits for STM32; TLS receive and timers continue.
  One pending Cloud command is supported. Contention returns an explicit busy response.
  Cloud-issued OTA requests retain the existing local-URL/signed-container restriction;
  arbitrary Xiaomi stock firmware URLs are not accepted by that updater.
- Cache the most recent command result. Other repeated IDs return an explicit error and
  do not execute again within the session. After 64 completed unique commands, drain for
  one second and reconnect with a fresh authenticated session. This bounds memory without
  permanently exhausting a long-lived session. Replay state is not persistent across sessions.
- Report fresh, validated canonical MIOT properties with `properties_changed`, using quoted
  decimal DID, numeric SIID/PIID and typed scalar `value`. No legacy `props` name mapping is
  invented. Poll the shared cache; do not issue a second series of UART GETs.
  The reporter supports up to 32 schema entries (currently 24), up to 8 per batch and
  at most 1367 serialized JSON bytes. These entry/batch caps are replacement limits.
  A rotating cursor avoids starving later entries. Acknowledgement commits the sent value,
  so an update arriving in flight remains eligible for the next report. An obsolete ACK cannot
  commit a newer batch. Timing, retries and what a new session reports are under
  "Reports and events" below.
- Upload the MCU's event occurrences with `event_occured`, one occurrence per message, oldest
  first and before property batches ("Reports and events").
- On disconnect, revoke queued worker requests. Already-running UART operations may finish,
  but their stale responses are discarded. Reconnect uses 3–300 seconds of exponential
  backoff plus jitter. LAN and Matter continue independently.

## Reports and events

Both kinds of upload share one place: at most one is unacknowledged at a time, on the session's
own task. The figures are decisions of this project ([DECISIONS.md](DECISIONS.md)), not
measurements of the stock firmware; what [STOCK_UART_CONTRACT.md](STOCK_UART_CONTRACT.md)
describes of it (a flush about once a second, one second between two reports of a property, a
failed report sent again) is the frame they were chosen in.

| | Property changes | Event occurrences |
|---|---|---|
| Message | `properties_changed`, `params` an array of `{did, siid, piid, value}` | `event_occured`, `params` an object `{did, siid, eiid, arguments}`, `arguments` an array of `{piid, value}`, empty for an occurrence without arguments; beside `params`, as the stock firmware sends them, `retry` (earlier sends of the occurrence), `timestamp` (UTC seconds) and `tick` (uptime in tenths of a second) |
| Source | The 24 properties of the map, read from the shared cache; a value older than 180 s or of a desynchronised link is not reported | Every `event_occured` line the UART engine accepted, whatever its identifiers; the MCU is answered `ok` before and regardless of the upload |
| Kept as | The latest value of each property; values in between are not reported | Each occurrence, in the order of arrival, never merged with an equal one |
| Per message | up to 8 properties, 1,367 bytes | 1 occurrence, up to 4 arguments, 95 bytes of arguments as sent |
| Waiting | nothing is queued: the cache is the queue | 4 occurrences; a fifth is not kept |
| Lifetime | until reported, or 180 s without a new reading | 30 min from arrival, with or without a session; then not sent (as stock) |
| Attempts | no limit: the value is sent until it is acknowledged or replaced | no limit within its lifetime (as stock) |
| Order | 8 changed properties per batch in the order of the map, from a cursor that moves on | Oldest first. An occurrence goes before a property batch; after a failed occurrence a waiting property batch goes first |

Timing, for both: the first upload 1.1 s after the login was accepted; the next one 1.1 s after
an acknowledgement; an upload counts as failed after 4 s without an answer or on an answer
without `result`; each failure in a row doubles the wait before the next upload, from 2.2 s to
35.2 s and then 60 s, and one acknowledged upload restores 1.1 s. Failed uploads never end the
session: that is judged by the keepalive.

At connect nothing is remembered from the session before: every property of the map that has a
fresh value is reported once, 8 per message, so the 24 properties take three messages and about
3.3 s plus the answers. Occurrences that arrived in the last 30 min are sent before them. With no
session, and with the Cloud client waiting for the network, occurrences older than 30 min leave
the queue so that the latest four are the ones kept. If the Cloud client is not enabled on the
unit, occurrences are logged and nothing else.

An occurrence can be reported twice: when the answer to it arrives after the 4 s, the retry
has gone out. It can be lost: when the queue is full, when it has more than 4 arguments or
they need more than 95 bytes, and after 30 min. Every loss is counted and the
count is logged as a warning when it changes. Occurrences are not stored across a restart.

What needs a unit, an account or a capture, and was not guessed:

| Open | Why it cannot be decided here |
|---|---|
| Whether the backend accepts these two messages as spelled, and for a device that is not bound to an account | No session with the backend has been made |
| Which occurrences the MCU emits, when, and with which arguments | The published model names four (`8:1`, `9:1`, `9:2`, `15:1`); none was observed ([STOCK_UART_GAPS.md](STOCK_UART_GAPS.md)) |
| Whether a notification in the manufacturer's application follows an upload, and how old an occurrence may be for it | Needs a bound unit |
| The stock firmware's limits for properties: per message, what it reports at connect and in which order | Not described in this repository. For occurrences they are known: 16 waiting, the newest refused when full, one message each, sent again until acknowledged or 30 min old; this firmware keeps 4 |
| Any rate limit of the backend, per device or per property | Not published; none is assumed beyond one upload per 1.1 s |
| Whether a report is expected for a property the Cloud itself has just written | Not known; a written property is reported when its confirmed value changes, like any other |
| `_otc.ncinfo` and `_otc.ncstat`: their members and when they are sent | Not published and not described in this repository |
| The diagnostic counters of the stock client | Not described in this repository |
| Stack and heap use of the two Cloud tasks with these uploads | Needs the ESP32 |

## Regions

One image serves the regions of the table. The region is a property of the unit's enrollment,
not of the build; the figures and what was not chosen are in [DECISIONS.md](DECISIONS.md).

| Cloud region | OTS host | Radio country given to the Wi-Fi driver |
|---|---|---|
| `de` (default) | `de.ots.io.mi.com` | `RO` |
| `i2` | `i2.ots.io.mi.com` | `IN` |
| `ru` | `ru.ots.io.mi.com` | `01`, the driver's world-safe setting |
| `sg` | `sg.ots.io.mi.com` | `01` |
| `us` | `us.ots.io.mi.com` | `US` |

- **Where the region comes from.** The optional key `region` of the enrollment record (namespace
  `xiaomi` of the device records; an unsigned 16-bit number, the first character in the low
  byte). It is read once, with the rest of that record, when the unit has no Wi-Fi journal. A
  record without the key is a unit of region `de`: every record that exists today.
  `tools/dev-enrollment.py` writes the key for a development board from `cloud_region` of the
  developer's JSON file and refuses a region outside the table.
- **Where it is kept.** In the Wi-Fi broker's journal, beside the radio country, as before
  ([WIFI_BROKER.md](WIFI_BROKER.md)); the format of the journal did not change. A journal is
  valid only if its region is in the table and its radio country is that region's. Restart,
  update and a factory reset keep both. A factory reset clears the account id and the Cloud
  switch and replaces the LAN token, so the Cloud client stays off after it.
- **Host.** The two characters of the region followed by `.ots.io.mi.com`, built for each
  connection from the enrollment the connection uses. Port, TLS name, root certificate and
  suites are the same for every region.
- **Radio country.** Given to the Wi-Fi driver when a configuration is applied and the driver
  has another one, and read back; a driver that does not take it fails the configuration, as a
  driver that did not take `RO` did before. `01` stands for the two regions whose countries the
  driver of the pinned SDK does not list. `RO` stays the country of `de` for every unit of that
  region, wherever in Europe it stands.
- **A region outside the table** (the mainland region `cn` included, whose host name is not of
  this form and is not described in this repository) has no host. In the enrollment record: the
  journal is created with the default region and the Cloud client off, an error line names the
  reason, and Wi-Fi, Matter and LAN start as without it. In a journal or in a change of
  enrollment: the state is refused as a whole, with the same line. In no case is a connection
  made to the server of a region nobody chose.
- **Name resolution and failure.** The host is resolved by the system resolver at every
  connection attempt, with the servers the network gave; no address is remembered and none is
  compiled in. A name that does not resolve, a refused connection and a certificate that does
  not verify are all a failed attempt: the same host again after 3 to 300 s with jitter. No
  other region's host, no host without the region, no fixed address and no UDP transport is
  tried instead. A lookup blocks the Cloud client's own task (priority 3) and nothing else:
  Matter, LAN and the UART engine run on their own tasks.
- **Change of region.** The Cloud client reads region and host from the published enrollment
  at every connection, so a committed change closes the session to the old host and opens one
  to the new, and the radio country follows with the configuration; no restart is needed.
  Matter's changes keep the region. The Bluetooth LE set-up ([XIAOMI_BLE.md](XIAOMI_BLE.md),
  "Wi-Fi provisioning") carries the region from the phone and commits it with the network, on a
  unit without a network; a region outside the table leaves the Cloud off and keeps the unit's.
  Otherwise a region is chosen when the journal is created, and changed on a development board
  by writing a new record image, which replaces the journal.
- **The stock firmware.** It takes any two characters as the region, stores them as given and
  builds the host the same way (`<region>.ots.io.mi.com`); with no region stored it uses
  `ots.io.mi.com`, the mainland server. It has no list of regions. The radio country is a field
  of its own in the set-up, stored apart from the region. This firmware keeps its table: a region
  it has no radio country for is not served, rather than sending the unit to a server nobody
  chose, and the radio country always follows the region.
- **What LAN shows.** Nothing new: `miIO.info` keeps its six fields, and discovery never
  carried a region. The log names the host when a login is acknowledged.

What issue #23 asks for:

| Asked | State |
|---|---|
| Region taken from provisioning, BLE or factory bundle | From the enrollment record, and from the Bluetooth LE set-up on a unit without a network, as above |
| Persisted in the broker journal | Yes, in the field the journal already had |
| OTS host and radio country derived from it | Yes, as above; on a real 3H the Cloud came online (2026-12-11) |
| The set of regions the stock firmware accepts for this model, and its behaviour on an unknown one | Any two characters, no list, the mainland server without one ("The stock firmware" above). This image's own set and behaviour are the ones above |
| The same image serves the EU and one other region without a rebuild | In the host tests, with a fake radio and without a network. Not on a unit, and not against a backend |

What needs a unit, an account or a capture, and was not guessed:

| Open | Why it cannot be decided here |
|---|---|
| Whether the hosts of `i2`, `ru`, `sg` and `us` exist under these names and present a certificate of the same root with the same name | Only the host of `de` is described in this repository; the others follow its form and the list of regions the manufacturer's application offers. No name was resolved and no connection made |
| The host of the mainland region, and any region not in the table | Not described in this repository |
| In which field and spelling the phone names the region during provisioning | No provisioning exchange was observed; `region` is this project's key |
| Whether a unit bound in one region can log in to another, and what the backend answers | Needs an account |
| What the stock firmware does when the name does not resolve or the server is unreachable: other names, remembered addresses, the UDP transport | Not described in this repository |
| Which radio country the stock firmware sets for each region | Not described in this repository |
| Whether the Wi-Fi driver accepts `01`, `IN` and `US` on this module, which channels and power it then uses, and whether a change while the station is associated disturbs the association | Needs the ESP32; the host tests use a fake radio |
| How long a failed lookup holds the Cloud task, and that Matter is unaffected meanwhile | Needs the ESP32 |

## Remote UDP (OTU)

Issue #22. The stock firmware has one UDP socket on port 54321 for the LAN and for a remote
"host" mode, in which the Cloud reaches the unit over UDP with the factory key instead of the LAN
token. Its packets, after the header: 1 the hello, 2 the keepalive acknowledged by the host, 3 a
request. Its login is `{"id":N,"method":"_otc.login","params":{"timestamp":T}}`, with
`otu_stat` (nine integers) added when there is something to report; a keepalive is a header
without a body; a request identifier is a random high half with the low 16 bits of the uptime in
milliseconds.

The host mode is switched on by one mode value only, which nothing in the stock image passes: on
a configured network the stock firmware runs the TLS client and the LAN alone, and its resolver
can order the host mode off but not on. The remote UDP path exists in its library and is not
used. **Decision: this firmware has no remote UDP path; the Cloud is reached by TLS only**
([DECISIONS.md](DECISIONS.md), 2026-12-07). Whether the current backend accepts this
firmware's TLS login stays open until a unit logs in.

## What issue #21 asks for

| Asked | State |
|---|---|
| `_otc.ncinfo`, `_otc.ncstat` | Not implemented: see the table above |
| MIOT event uploads | Implemented as above; not run against the backend |
| Events as Matter events | Not implemented: which occurrence means what, and with which polarity, has to be seen on a unit before a Matter event is defined for it |
| Complete diagnostic counters | Not implemented. One counter exists, of occurrences not uploaded |
| Blacklist and back-off policy of the stock client | Known, not copied. The stock client tries the next host of the list it resolved after each failed connection; when every host has failed it stops, reports `ots_desolate` with the host and port 10001, and resolves the list again before it starts anew. It never falls back to UDP. This client resolves one host per region and reconnects after 3 to 300 s with jitter, resolving the name again at each attempt |
| `action` from the Cloud, decided as on LAN | Cloud commands go through the same dispatcher as LAN commands, so the decisions of [MIIO_LAN.md](MIIO_LAN.md), "Actions", apply unchanged; not run against the backend |

## Unbinding

Issue #18. The backend binds a unit to an account; the unit takes no part beyond coming online
with its DID and the account id it was given. The stock firmware's binding methods, and this
firmware's answer to each:

| Method | Stock firmware | This firmware |
|---|---|---|
| `miIO.bind_stat`, `user.bind_key` | answers `["ok"]` and clears the bind key it held in memory | answers `["ok"]`, from the LAN or the Cloud |
| `miIO.restore` | from the LAN: error -30020 "service not available". From the Cloud: answers `["ok"]`, forgets the network, the account, the offset from UTC, the region and the Bluetooth registration, keeps the LAN token and the DID, restarts 4 s later | from the LAN: the same error. From the Cloud: answers `["ok"]`, forgets the account, the Cloud switch, the offset from UTC and the Bluetooth registration, keeps the network, the region and the LAN token, restarts 4 s later |
| `miIO.reboot` | answers `["ok"]`, restarts 4 s later | the same, from the LAN or the Cloud |

The bind key that the phone sends during the set-up (`miIO.config_router`, or the Bluetooth LE
frame 9) is never sent to the Cloud and never stored by the stock firmware; this firmware keeps
it nowhere either. Unbinding is therefore the Cloud's `miIO.restore` alone.

The network stays: on this unit it is shared with Matter ([WIFI_BROKER.md](WIFI_BROKER.md)), and
a unit removed from the manufacturer's application stays on its fabrics. After the restart the
Cloud client is off (no account, no switch); the LAN keeps its token. A new owner binds the unit
through the Bluetooth LE set-up, which a unit with a network refuses: the owner removes the
network first, from Matter or with a factory reset ([LIFECYCLE_RECOVERY.md](LIFECYCLE_RECOVERY.md)).

The account leaves the Wi-Fi broker's journal before the answer (`Broker::ForgetAccount`, only
outside a transaction), and the restart is reserved before that, so the journal never changes
without one. The running Cloud session is left to answer; the enrollment it reads changes at the
restart. Refusals: an update or another lifecycle action in progress, or a transaction of the
broker, answer -30012 "busy". Busy after the restart was reserved means that the unit restarts
still bound.

## Per-device identity and activation

The private module reads the owner's device eFuses at runtime. It verifies the stock CRC8
(poly `0xD5`, non-reflected, initial/final zero) over `MAC6 || raw DID8 || raw PSK16`, rejects
invalid keys and converts DID from its confirmed raw big-endian byte sequence. It exposes
DID and signing, not a key-export API. Key scratch buffers are zeroized after use. This is
software custody, not a claim that ESP32 RAM/eFuses are physically non-extractable.

Stock stores a combined CRC where ESP-IDF normally expects a MAC-only CRC. Before any radio
initialization, the firmware validates the complete stock record and installs its base MAC
with the normal IDF API. It does not globally ignore MAC CRC errors or write an eFuse.
`CONFIG_BOOTLOADER_APP_ANTI_ROLLBACK` is forbidden by both the application compile guard and
final image verifier: its BLOCK3 secure-version bits overlap Xiaomi identity. Signed
monotonic application OTA and the application's boot health check remain enabled.

Cloud activation is per device. On the first missing broker journal, the enrollment record
(namespace `xiaomi` in the device record range) is imported into the journal; subsequent boots
use the committed snapshot. Cloud needs `cloud_enabled=1` and the owner's genuine numeric
`account_uid` beside the DID, MAC and LAN token of that record; without them Cloud stays
disabled. Runtime also requires the DID and MAC to match this device. On a unit that ran the
stock firmware bound to an account in a region this image serves, the first start creates the
record with the account and the Cloud switch on ([STORAGE_MAP.md](STORAGE_MAP.md), "What `minvs`
holds"): the unit keeps its entry in the manufacturer's application. Not tried on a unit.

Radio country and Cloud region follow the enrollment ("Regions"); a unit without a region in
its record has **RO** and **de**. This version does not change
Wi-Fi credentials from Cloud, introduce a second Wi-Fi owner, or alter Matter's existing
commissioning-window policy.

## Software still missing

- Account binding over Xiaomi BLE: the FE95 service with registration, login and the Wi-Fi set-up
  is built behind `CONFIG_XIAOMI_BLE` ([XIAOMI_BLE.md](XIAOMI_BLE.md)), but the bind key is
  collected and dropped (issue #18). Unlink is the Cloud's `miIO.restore` ("Unbinding").
- `_otc.ncinfo`/`_otc.ncstat` and complete diagnostic counters. No remote OTU path is planned ("Remote UDP (OTU)").

These are software gaps, not work that can be satisfied merely by a successful build or HIL test.
Normal BLE authentication/provider details remain incomplete in the available reconstruction.

## Evidence and qualification

Host checks run through `tools/run-host-tests.sh --sanitize --coverage`; the Cloud-specific
report is `build/host-tests/xiaomi/coverage.txt`. Fixtures cover independent synthetic HMAC
and CRC vectors, all single-bit identity corruption, record fragmentation, authentication
failures, correlation/deadlines, asynchronous cancellation, duplicate commands, rotation
recovery, reporting snapshots/retries, the queue of event occurrences (order, attempts, age,
overflow, a producer and a consumer on two threads), the wait after failed uploads and periodic
metadata. The regions are covered by `tools/run-wifi-broker-tests.sh`: the table and the host of
every region, all 65,536 values a region can have, the journal's codec and validity, the import
of the enrollment record with a fake radio, and the publication of a changed region. Native TLS, eFuse reads,
NVS startup and actual backend acceptance are compiled but not executed by these fixtures.

See [validation](VALIDATION.md) for exact final build sizes/hashes and review evidence.
Runtime heap minima and stack high-water marks with Matter + TLS + BLE + OTA still require
measurement on the ESP32; linker DRAM availability is not the free heap.

Workspace source evidence:
`Exports/coexistence-review/cloud-ble-implementation-spec.md`,
`cloud-implementation-addendum.md` and `cloud-miot-reporting.md` with their hash manifests.
The addendum resolves UID, CRC and DID byte order; the reporting trace supersedes the
initial specification's generic legacy-`props` guidance for the mb3 UART path.
