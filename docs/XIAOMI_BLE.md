# The vendor's Bluetooth LE side beside Matter's

Issues #14 to #17: one owner of Bluetooth LE advertising and of the NimBLE host, shared by
Matter's commissioning and by the vendor's FE95 service, the registration and login of that
service, and the Wi-Fi set-up that follows them. This page says what is built, what it does, where every number comes from, what is a
refusing stub and what nobody has seen work.

**Status.** Behind `CONFIG_XIAOMI_BLE`, off by default and on in the 3H image
(`tools/product_catalog.py`; [DECISIONS.md](DECISIONS.md), 2026-12-11): a stock-MCU model
contains none of it, and `tools/verify-firmware.py` refuses an image that contains a part of it
without the option. With the option on, the vendor's service is registered beside Matter's, with the
characteristics, advertisement values and registration and login of the stock firmware, and the
vendor's advertisement can share the air with Matter's. A phone that registered or logged in can
give a unit without a network its Wi-Fi network, account and region ("Wi-Fi provisioning"); the
Wi-Fi broker commits them only once the station has an address. Nothing here ran on a purifier,
against a phone or against the vendor's backend. The host tests use a stand-in for NimBLE and a phone
written from the protocol's side.

## What is built

| Part | File | Tested by |
|---|---|---|
| The rule that shares the one advertising set: a pure function | `main/ble_adv_arbiter.c` | `tests/ble_adv_arbiter_test.c` |
| The vendor's advertisement, as bytes | `main/xiaomi_beacon.c` | `tests/xiaomi_beacon_test.c` |
| Which stack a connection belongs to, and the vendor's one session | `main/ble_router.c` | `tests/ble_router_test.c` |
| Registration and login: a pure state machine | `main/xiaomi_ble_auth.c` | `tests/xiaomi_ble_auth_test.c` |
| The live session around it: the token in force, the answer to send, the version value | `main/xiaomi_ble_session.c` | `tests/xiaomi_ble_session_test.c`, and through the coordinator |
| The NimBLE side: the redirected functions, the event entry, the two services | `main/ble_coordinator.c` | `tests/ble_coordinator_test.c`, against `tests/support/nimble` |
| Lock, clock, timer, random bytes, the MCU's product number and the Wi-Fi address on the unit | `main/ble_coordinator_port.c` | built by CI only |
| The option is all or nothing in an image | `tools/xiaomi_ble.py` | `tests/xiaomi_ble_build_test.py` |

The fixture of the coordinator is the unit's source file compiled against a stand-in for NimBLE's
host and controller, with a model of how the Matter SDK's BLE manager advertises, registers its
service and reacts to its events, and with phones that answer whatever is on air. It walks
through every transition of the commissioning window by hand, and then at random: six runs of
20,000 steps in which the window opens, is refreshed and closes, phones connect (some in the
moment the advertisement changes), use a service, try the other one and leave, and the offer
changes, with the properties of "The rule" and "Routing" checked at every step against which
advertisement each phone really answered.

`tools/run-ble-tests.sh` runs the tests, as part of `tools/run-host-tests.sh`. The build workflow
checks that the 3H image it builds has the option; `tools/xiaomi-ble.kconfig` turns it on in a
bench build of another configuration.

## One advertising set, one owner

The classic ESP32 has no extended advertising, so there is one advertising set and one
advertisement on air at a time ([MIIO_COEXISTENCE.md](MIIO_COEXISTENCE.md)). Matter's BLE manager
uses it through five NimBLE functions and has no place where an application could be asked first:
it starts, stops and restarts its advertisement from several paths of its own state machine, and
it tells the application afterwards.

With the option, the linker redirects those five functions, and the one Matter registers its
service with, to the coordinator (`-Wl,--wrap`, the mechanism the storage gate uses for NVS).
Matter's code and the SDK are not changed and no patch is added. What Matter asks for is recorded
and carried out by the coordinator:

| Matter calls | The coordinator |
|---|---|
| `ble_gap_adv_set_data`, `ble_gap_adv_rsp_set_data` | keeps the bytes, and hands them to NimBLE at once unless the vendor's advertisement is on air |
| `ble_gap_adv_start` | records address type, parameters and Matter's event handler, and puts Matter's advertisement on air before it returns; NimBLE's own result goes back to Matter |
| `ble_gap_adv_stop` | stops Matter's advertisement if it is the one on air; the vendor may follow 100 ms later |
| `ble_gap_adv_active` | answers what NimBLE would answer if Matter were alone: whether Matter's last start is still in force |
| `ble_gatts_add_svcs` with Matter's service | registers Matter's service behind a guard (below), then the vendor's |

Every caller of these functions in the image is redirected, not only Matter's. The linker's
cross-reference table of the image before this change names the others: NimBLE's check that the
service table may still be changed, which asks whether an advertisement is active and runs
before anything advertises, and the registration of NimBLE's own two services, which passes
through. Until Matter has registered its service, and for ever if the
coordinator cannot set itself up (no lock or timer, a Matter service of an unexpected shape), every
redirected function is NimBLE's own.

Because the coordinator sits below every path by which Matter opens its window, a window that is
reopened, refreshed or closed is seen at the moment it happens, and Matter's request is carried
out in the same call: there is no admission that could be bypassed and no stop to wait for.

### The rule

`ble_adv_arbitrate()` takes what Matter asked for (nothing, its fast interval, its slow interval),
the number of Matter and vendor connections, what the vendor side offers, and the time; it
returns whose advertisement is to be on air, the vendor's interval, when to decide again, and
whether the vendor's connection is to be closed. In the order it is applied:

1. **A Matter connection exists:** the vendor's advertisement is not sent, and a vendor
   connection is closed, authorised or not. Matter's own advertisement, if it asks for one beside
   its connection, is sent.
2. **Matter advertises at its fast interval** (the first 30 s of a window): Matter's
   advertisement only.
3. **Matter advertises at its slow interval and the vendor side is unprovisioned:** the two
   alternate. A cycle starts with Matter's slice at the moment Matter asked.
4. **Matter does not advertise:** the vendor's advertisement, if the vendor side has something
   to offer and has no connection.

A vendor connection that nothing has authorised is closed after 15 s. While one exists the
vendor's advertisement is not sent, and Matter's is not interrupted.

| Number | Value | Where it comes from |
|---|---:|---|
| Matter's slice of a cycle | 2,000 ms | Four advertisements at the 500 ms the SDK uses for slow advertising on this platform (`CONFIG_BLE_SLOW_ADVERTISING_INTERVAL_MIN` = 800 units of 0.625 ms) |
| Longest pause between two Matter advertisements | 1,200 ms | The longest slow interval the Matter SDK allows itself (`CHIP_DEVICE_CONFIG_BLE_SLOW_ADVERTISING_INTERVAL_MAX`, 1,920 units). A commissioner must find a unit that advertises this rarely in any case |
| The vendor's slice | 700 ms | The pause minus Matter's own interval, at most 700 ms; with a Matter interval that leaves less than 300 ms there is no alternation |
| Share of the cycle | 74 % Matter, 26 % vendor | 2,000 of 2,700 ms |
| The vendor's interval in a slice | 100 ms | Seven advertisements in a slice |
| The vendor's interval alone, unprovisioned | 250 ms | A choice: a phone that scans in the foreground finds it within a second; three packets every 250 ms beside Wi-Fi |
| The vendor's interval alone, provisioned | 1,000 ms | A choice: nothing waits for it |
| Fast or slow | at or below `CONFIG_BLE_FAST_ADVERTISING_INTERVAL_MAX` | Matter's own parameters; no clock of the coordinator's |
| Wait after Matter stopped or a connection ended | 100 ms | Matter usually asks again within one pass of its state machine; without the wait the vendor's advertisement would be started and stopped for a few milliseconds |
| Unauthorised vendor connection | 15 s | The time the vendor's public library gives its own authentication (`MIBLE_STD_SERVER_TIMEOUT`) |
| Retry | 1 s | When the host is not ready or NimBLE refused to stop or start an advertisement |
| A connection of unknown owner | reported within 100 ms of a change of advertisement; closed after 15 s | See "Routing" |

What the vendor side offers comes from the committed enrollment
([WIFI_BROKER.md](WIFI_BROKER.md)): nothing until an enrollment is published, unprovisioned while
it holds no Bluetooth registration, provisioned when it does. The registration it holds is the
token a phone logs in with ("Registration and login"). A unit without a product number (below)
offers nothing whatever the enrollment says. The MCU gives its number some seconds after the
start: until then the offer waits, looked at again every second, and begins with the number. (It
was once taken for a failure of the vendor side, which then stayed off until the next start; the
order of the start decided whether a unit was ever found by a phone.)

### What can go wrong, and who pays

- NimBLE refuses the vendor's advertisement, its data, or the unit has no public address:
  Matter's advertisement is back in the same call, and the vendor side is off until the next start.
- NimBLE refuses to stop the advertisement on air, for whatever reason: nothing else is started,
  and it is tried again after a second or when a connection is reported. If Matter asked
  meanwhile, its call succeeds as it would alone and its advertisement starts then.
- NimBLE refuses Matter's advertisement in Matter's own call: Matter gets NimBLE's answer, as
  without the coordinator. After a vendor slice: it is tried again every second.
- The vendor's service cannot be registered: Matter is served, the vendor side stays off.

## The vendor's advertisement

One service-data element under FE95, after the flags. The layout is the one of the vendor's
public library ([`mible_beacon.h`, `mible_beacon.c`](https://github.com/MiEcosystem/mijia_ble_common/tree/847ee73ca9ba496a91483d300a8bd6a7666a8c0c));
the encrypted object and the mesh field of that library are not built.

| Bytes | Content |
|---|---|
| `02 01 06` | Flags: general discoverable, no BR/EDR |
| length, `16`, `95 FE` | Service data, 16-bit identifier FE95 |
| 1 | Frame control, first byte: bit 4 address included, bit 5 capability included (bits 3, 6, 7, for encryption, object and mesh, are never set) |
| 1 | Frame control, second byte: bit 0 registered, bit 1 bond confirmation, bits 2 to 3 authentication mode, bits 4 to 7 version |
| 2 | Product number, least significant byte first |
| 1 | Frame counter: one more for every advertisement the coordinator starts |
| 6 | The advertiser's address, as it is sent |
| 0 or 1 | Capability |
| 0 or 2 | Two bytes of the Wi-Fi address, exactly when bits 3 and 4 of the capability are both set |

**The values.** Those of the stock firmware, as build options with the stock values as defaults:

| Field | Value | Option |
|---|---|---|
| Frame control | `30 30`: address and capability; version 3, authentication mode 0, the registered bit clear whether the unit is registered or not | `CONFIG_XIAOMI_BLE_BEACON_VERSION` (3), `_BEACON_AUTH_MODE` (0) |
| Product number | the one the MCU gives with `ble_config set` at start (1182 on the purifier); until it has, the build's, 0 by default | `CONFIG_XIAOMI_BLE_PRODUCT_ID` |
| Capability | `1d` | `CONFIG_XIAOMI_BLE_BEACON_CAPABILITY` (29) |
| Wi-Fi address | its last byte, then the one before | follows from the capability |

**While the product number is 0 the advertisement is never sent.** The unprovisioned and the
provisioned form therefore differ only in when and how often they are sent.

**Address.** The vendor's advertisement is sent from the unit's public address, which is the one
the beacon names; Matter's is sent from the random address Matter draws at every start, as before.
The two therefore look like two devices to a scanner, which is what two advertising sets would
give. The stock unit, which has no Matter, uses the public address too.

## The vendor's service

The service and its characteristics are those of the stock firmware, in its order:

| Characteristic | Identifier | Properties | Length | What the firmware does |
|---|---|---|---:|---|
| Service | FE95 | primary | | |
| Token | 0001 | write, notify | 12 | registration and login; the unit's answers are notified here |
| Product | 0002 | read | 2 | reads empty, as on the stock unit |
| Version | 0004 | read | 20 | empty until a registration completes, then the version under the new token |
| Wi-Fi | 0005 | write, notify | 20 | the set-up frames of an authorised session, and its status ("Wi-Fi provisioning") |
| Control | 0010 | write | 4 | starts a registration or a login |

Writes are bounded before anything looks at them: at most 20 bytes, the payload of the smallest
ATT packet and the longest value of the service, copied into a buffer on the stack of the NimBLE
host task. Nothing is allocated in a callback: the state is static and sized at build time, and
what it measures is in [SIZE_BUDGET.md](SIZE_BUDGET.md).

## Registration and login

The vendor's legacy scheme, as the stock firmware runs it: RC4 with a fresh key schedule for
every use, under keys mixed from the unit's public Bluetooth address and product number, and a
12-byte token that a registration draws and a login proves. Words are four bytes, least
significant first. `a0` to `a5` are the bytes of the public address, least significant first as
it is sent; `p0` and `p1` those of the product number.

| Key | Bytes |
|---|---|
| A | `a0 a2 a5 p0 p0 a4 a5 a1` |
| B | `a0 a2 a5 p1 a4 a0 a5 p0` |

**Registration**, admitted only while the unit holds no registration in its enrollment (the
vendor side offers "unprovisioned"):

1. The phone writes `DE85CA90` to the control characteristic.
2. It writes 12 bytes to the token characteristic. The token is RC4(A, those bytes); the unit
   notifies RC4(B, those bytes) on the token characteristic.
3. It writes 4 bytes there. Unless RC4(token, them) is `FA54AB92` the exchange fails. Otherwise
   the session is authorised, and the version characteristic reads RC4(token, version), 20 bytes:
   the firmware's version, `_`, the version number the MCU gave in four digits, zeros after.

   The phone application in use in December 2026 does not send these 4 bytes: after the unit's
   answer it writes the set-up's first frame (the start with the account's id, 10 bytes) to the
   Wi-Fi characteristic under the new token. That frame, read well under the token (length 8,
   type 0), completes the registration as the confirmation does, and counts as the set-up's
   start; any other write there fails the exchange. Seen on a development board with the
   application on a phone: register, token, then the set-up, with no confirmation.

**Login**, with the token of the committed enrollment, or of a registration since the last
start:

1. The phone writes `CD43BC00` to the control characteristic. The unit draws four random bytes R
   and notifies RC4(token, R).
2. The phone writes a 4-byte proof. Under the token with its first four bytes XOR R, the unit
   decrypts it and notifies `369A58C9`, whatever the proof is. It is authorised if the proof is
   `93BFAC09`; otherwise the exchange fails.

**In an authorised session** a write to the Wi-Fi characteristic is a set-up frame under the
token ("Wi-Fi provisioning"). A new login or registration
can start in an authorised session, which is then no longer authorised until it completes.

A failed exchange, and the end of a session that was not authorised, leave the unit with the
stored token. A session that nothing authorised is closed after 15 s ("The rule"; the stock unit
gives up an exchange after 10 s without closing the link). A write in the wrong state is refused
and changes nothing. A failed proof is acknowledged at the ATT level, like an accepted one: the
answer is what tells the phone.

**Storage.** The token is the Bluetooth registration of the Wi-Fi broker's enrollment
([WIFI_BROKER.md](WIFI_BROKER.md)), which commits it with the network it was registered for; the
coordinator takes it from every published enrollment. A registration that completes over the air
is in force from then on, but it is stored only when the Wi-Fi set-up that follows it commits:
a unit restarted before that has none, and the phone registers again. A session in
progress goes on with the token it started with when the enrollment changes, unless it completes
a registration itself.

**Weakness.** The scheme is weak: anyone who records a registration and knows the unit's address
and product number has the token. It is offered for parity with the stock firmware, and only
while the unit holds no registration.

## Wi-Fi provisioning

Issue #17. After a registration or a login, the phone writes the set-up on the Wi-Fi
characteristic, one frame per write, each under the token (`main/xiaomi_ble_net.c`). A frame
is `[length, type, data]`. A field longer than one frame comes in pieces: the unit appends each
piece, and the piece whose first byte equals its own data length ends the field. One fill count
serves all fields, as on the stock unit.

| Type | Field | Size | Used for |
|---|---|---|---|
| 0 | start, with the account id (least significant byte first) | 8, in one piece | the enrollment's account; ignored while a set-up is being written |
| 1 | SSID | up to 32 | the network |
| 2 | password | up to 64 | the network; its last piece applies the set-up |
| 3 | apply without a password | 0 | an open network |
| 4 | cancel | 0 | drops what was written and rolls back a set-up in progress |
| 5 | offset from UTC, seconds | 4 | the enrollment's offset; another length, or more than 12 h either way, gives 8 h, as on the stock unit |
| 6 | Cloud region, 2 characters and a zero | 3 | the enrollment's region, if the image has a host for it |
| 7 | time zone name | up to 32 | kept with the set-up, not stored |
| 8 | kind of set-up | up to 32 | kept with the set-up, not stored |
| 9 | bind key | up to 64 | kept with the set-up, not stored (account binding, issue #18) |
| 10 | radio country, 2 characters and a zero | 3 | not used: the radio country is always the region's |

A piece that would overflow its field is dropped; any other type is ignored. Frames before a
start do nothing. Applying hands the set-up, with the registration of the session, to the Wi-Fi
broker on the CHIP task ([WIFI_BROKER.md](WIFI_BROKER.md), "Xiaomi set-up"). The broker takes
it only on a unit with no network, no fabric, no armed fail-safe, no other transaction and no
image under trial; otherwise nothing happens and nothing is said, as on the stock unit, which
ignores a set-up once its Wi-Fi is configured.

**Status.** From the moment the set-up is applied until the session ends, the unit notifies one
byte on the Wi-Fi characteristic every second, if the phone subscribed to it:

| Byte | Meaning |
|---|---|
| 0 | started |
| 1 | no association within 35 s |
| 2 | associated, with an address; the set-up is committed |
| 3 | the Cloud session is online |
| 4 | no SSID |
| 5 | the access point refused the key |
| 6 | nothing: not sent |

A set-up that ends with 1, 4 or 5, or that the phone cancels, is rolled back: the unit has no
network again and its enrollment is the one before. The stock unit stores the account, region
and network before it connects; this one stores them only with the address, so a wrong password
leaves nothing behind.

## Routing

A connection belongs to the stack whose advertisement it answered. The coordinator starts every
advertisement itself and gives NimBLE the owner as the argument of the event handler; NimBLE
keeps that argument with the connection and hands it back with every one of its events.

| | Connection made from Matter's advertisement | Connection made from the vendor's advertisement |
|---|---|---|
| Connection, subscription, MTU and all other events | passed to Matter's handler unchanged, with its result returned to NimBLE | never passed to Matter |
| Matter's characteristics | Matter's callback, unchanged | refused with "not permitted" before Matter's callback runs |
| The vendor's characteristics | refused with "not permitted"; the provider is not called | the vendor session |

Matter's side of this needs the guard: a phone connected through the vendor's advertisement can
see Matter's characteristics, and the SDK's callback would take a write from it as the start of
a Matter session. The coordinator therefore registers a copy of Matter's service definition in
which each access callback is its own, which asks the table and then calls Matter's. Matter's
service is registered first, so its attribute handles are the ones it has without the option.

**A connection made while the advertisement changes.** The controller accepts a connection and
tells the host a moment later; NimBLE then gives the connection to whoever advertises at that
moment. If the coordinator changed the advertisement from one stack's to the other's in between,
the owner NimBLE reports is the wrong one. A connection reported within 100 ms of such a change
is therefore **nobody's**: Matter is not told of it, no vendor session begins, the vendor's
advertisement is not sent while it exists, and it is closed after 15 s. It becomes a stack's by
the first attribute it touches, a write, a read or a subscription: Matter's, and Matter is then
told of the connection before it gets that first access, as it is of every connection; or the
vendor's, and the session begins there. In the same moment the controller may still be
advertising although NimBLE holds the advertisement to be over, so the coordinator stops it
once more; that also happens when Matter restarts its own advertisement and a connection is
reported within 100 ms, and it is the one HCI command the coordinator adds to what Matter asks
for when the vendor side offers nothing. 100 ms is a choice: an event the controller had queued
is processed within a few milliseconds, and a connection that really answered the new
advertisement and is caught by the rule loses nothing but the early notice.

The vendor session has a generation that changes whenever a session begins or ends. It is
authorised only by a provider's verified completion (registered, or logged in) that names the
connection and generation it was asked for, while that session is still the live one; a
completion for another connection or generation, an invented value, and anything after a
revocation authorise nothing. Disconnection, revocation and a reused connection handle end the
session: authorisation and subscriptions are dropped and the provider is told to forget what it
derived. A new exchange, or a failed one, in an authorised session takes the authorisation away.
Every write of a live session reaches the provider, an authorised one too. The coordinator sends
the answer to a write only if `ble_router_can_notify()` holds for the session it was made in.

## Refusing stubs, and why

| Not implemented | Why | What the firmware does instead |
|---|---|---|
| The bind key, time zone name and kind of set-up | Account binding is issue #18; the rest has no user here | Collected and dropped |
| A set-up on a unit that has a network | The stock unit ignores it too; a new network goes through Matter or a factory reset | Ignored, nothing notified |
| Changes of the offer while the unit runs, other than a published enrollment | Nothing else changes it | The offer follows the committed enrollment |

**Link-layer pairing.** Nothing implemented here uses it, and the NimBLE security manager stays
off (`CONFIG_BT_NIMBLE_SECURITY_ENABLE=n`, 25 KB). The stock firmware authenticates in the
application ("Registration and login") and does not pair.

**NimBLE options.** None of the options turned off on 2026-11-30 is turned on again: the
advertisement is built as bytes (no `EXTRA_ADV_FIELDS`), and the service is registered by hand.

## Not verified without hardware

- Whether the vendor's phone application completes a Wi-Fi set-up with this unit, which fields
  it sends and in which order, and whether it accepts the status bytes as sent. The Cloud's
  acceptance of the account afterwards is issue #22.

- Whether the vendor's phone application finds a unit that advertises like this, registers and
  logs in: the exchange is the stock firmware's, but it has only met a phone written for the
  tests. The 26 % share of the air during Matter's slow phase. Whether a Matter commissioner is
  affected by pauses of 700 ms in the slow phase.
- Whether the phone application tolerates the unit's answers being sent as notifications from
  inside the write, before the write's own response.
- The alternation on a real controller: how long stopping and starting takes (four HCI commands
  per change), and what the timer's 10 ms resolution does to the slices.
- Coexistence with Wi-Fi: the radio is shared, and every advertisement takes air time from it.
- How often a connection is reported within 100 ms of a change of advertisement, and whether the
  vendor's phone application and a commissioner behave as the rule for such a connection expects
  (a commissioner writes before it subscribes; the application's order is not known).
- A vendor connection and a Matter connection in the controller at once, in the moment before
  the vendor's is closed.
- Heap: the attribute table grows by thirteen attributes, two of them subscription descriptors.
- What Matter's commissioning does when a vendor central holds a connection while the window is
  open (rule 1 closes it as soon as a commissioner connects).
