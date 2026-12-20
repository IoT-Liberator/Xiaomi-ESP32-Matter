# Xiaomi BLE setup alongside Matter commissioning

The five purifier release profiles enable `CONFIG_XIAOMI_BLE`. On the
classic ESP32, Matter commissioning and Xiaomi FE95 share one NimBLE host
and one advertising set. Matter takes priority. The Xiaomi service handles
registration, login and initial Wi-Fi setup for Xiaomi Home. It does not
carry normal Matter controls, serve miIO LAN requests or transfer backups.

**Advertising depends on the MCU.** The [coordinator](../main/ble_coordinator.c)
uses the product number from `ble_config set` or the configured fallback
`CONFIG_XIAOMI_BLE_PRODUCT_ID`. A value of zero suppresses FE95 advertising.
The [Smartmi simulator](../sim/purifiers/peer.py) sends no product number
for `za1`, and the default fallback is zero. Matter commissioning remains
available. Xiaomi Home BLE setup is unverified on physical Smartmi units.

For MJSTG1 FULL, see [Xiaomi Home hotspot setup](../robot/docs/SOFTAP.md).
For the user-facing setup sequence see [joining an existing network](XIAOMI_BLE_WIFI_PLAN.md).
The [service lifecycle](SERVICE_LIFECYCLE.md) determines whether BLE is active.

## What is built

| Part | File | Tested by |
|---|---|---|
| The rule that shares the one advertising set: a pure function | `main/ble_adv_arbiter.c` | `tests/ble_adv_arbiter_test.c` |
| The vendor's advertisement, as bytes | `main/xiaomi_beacon.c` | `tests/xiaomi_beacon_test.c` |
| Which stack a connection belongs to, and the vendor's one session | `main/ble_router.c` | `tests/ble_router_test.c` |
| Registration and login: a pure state machine | `main/xiaomi_ble_auth.c` | `tests/xiaomi_ble_auth_test.c` |
| The live session around it: the token in force, the answer to send, the version value | `main/xiaomi_ble_session.c` | `tests/xiaomi_ble_session_test.c`, and through the coordinator |
| The NimBLE side: the redirected functions, the event entry, the two services | `main/ble_coordinator.c` | `tests/ble_coordinator_test.c`, against `tests/support/nimble` |
| Lock, clock, timer, random bytes, the MCU's product number and the Wi-Fi address on the unit | `main/ble_coordinator_port.c` | ESP32 integration build |
| The option is all or nothing in an image | `tools/xiaomi_ble.py` | `tests/xiaomi_ble_build_test.py` |

Run `tools/run-ble-tests.sh` directly or through `tools/run-host-tests.sh`.
The coordinator fixture uses a NimBLE test double, a Matter advertising
model and simulated phones. It exercises window changes, connection races,
cross-service access and session teardown.

## One advertising set, one owner

The coordinator wraps NimBLE's advertising and service registration functions
at link time. It records Matter's requests and schedules FE95 around them.

| Matter calls | The coordinator |
|---|---|
| `ble_gap_adv_set_data`, `ble_gap_adv_rsp_set_data` | keeps the bytes, and hands them to NimBLE at once unless the vendor's advertisement is on air |
| `ble_gap_adv_start` | records address type, parameters and Matter's event handler, and puts Matter's advertisement on air before it returns; NimBLE's own result goes back to Matter |
| `ble_gap_adv_stop` | stops Matter's advertisement if it is the one on air; the vendor may follow 100 ms later |
| `ble_gap_adv_active` | answers what NimBLE would answer if Matter were alone: whether Matter's last start is still in force |
| `ble_gatts_add_svcs` with Matter's service | registers Matter's service behind a guard (below), then the vendor's |

The wrappers also receive NimBLE's own registration and state checks.
Before Matter registers its service, or if the coordinator cannot initialize
its lock, timer or service wrapper, calls pass through to NimBLE.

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

An unauthorized FE95 connection closes after 15 seconds. While connected,
the device suppresses FE95 advertising and keeps Matter available.

| Scheduling parameter | Value |
| --- | --- |
| Matter interval during alternation | 2,000 ms of advertising per cycle |
| FE95 share | Up to 700 ms per cycle, at 100 ms intervals. Skip if less than 300 ms fits within the 1,200 ms Matter gap. |
| FE95 alone | 250 ms intervals before registration, 1,000 ms once registered |
| Delay after Matter stops or a connection ends | 100 ms |
| Unresolved connection owner | Classify events within 100 ms of an advertising change using the first attribute access. Close after 15 s if unresolved. |
| Retry for host readiness and rescheduling | 1 s |

The coordinator waits for [committed enrollment](WIFI_BROKER.md) and a
nonzero product number. The MCU can supply the number after startup.
The coordinator rechecks every second. BLE registration determines which
FE95 schedule applies.

### Advertising failures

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
| Product number | the one the MCU gives with `ble_config set` at start (1182 on 3H); until it has, the build's, 0 by default | `CONFIG_XIAOMI_BLE_PRODUCT_ID` |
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

Xiaomi BLE uses a 12-byte registration value, separate from the primary
miIO LAN token and Matter commissioning data. The service authenticates
at the application layer. The legacy exchange offers limited protection
against nearby observers. Perform initial setup in a trusted environment.

A phone can complete registration with an explicit confirmation or with
the first valid Wi-Fi setup start frame. Login uses the stored registration.
Only an authorized session can submit network settings. A new exchange
suspends authorization until it succeeds. Failure or disconnection discards
transient session state.

The new registration takes effect for setup immediately. The Wi-Fi broker
persists it only with a committed network. Restarting before commit requires
registration again if the appliance had none saved. A connected session
continues with its own registration until it ends or completes a new one.

## Wi-Fi provisioning

After registration or login, the phone writes the set-up on the Wi-Fi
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
| 9 | bind key | up to 64 | transient only. Account binding belongs to Xiaomi Cloud |
| 10 | radio country, 2 characters and a zero | 3 | not used: the radio country is always the region's |

The receiver discards oversized fragments and unknown types. Only a start
frame can begin setup. Applying the candidate hands it to the [Wi-Fi broker](WIFI_BROKER.md#xiaomi-set-up).
Setup requires a device without a saved network or fabric, no armed
fail-safe, no concurrent transaction and no pending trial or migration.
A refused attempt produces no status notification.

After admission, a subscribed phone receives one status byte every second
until the session ends.

| Byte | Meaning |
|---|---|
| 0 | started |
| 1 | no association within 35 s |
| 2 | associated, with an address; the set-up is committed |
| 3 | the Cloud session is online |
| 4 | no SSID |
| 5 | the access point refused the key |
| 6 | nothing: not sent |

Statuses 1, 4 and 5, or a cancellation before commit, leave the original
enrollment in place. Status 2 confirms the network commit. Status 3 depends
on a separate [Cloud session](XIAOMI_CLOUD.md).

## Routing

A connection belongs to the stack whose advertisement it answered. The coordinator starts every
advertisement itself and gives NimBLE the owner as the argument of the event handler; NimBLE
keeps that argument with the connection and hands it back with every one of its events.

| | Connection made from Matter's advertisement | Connection made from the vendor's advertisement |
|---|---|---|
| Connection, subscription, MTU and all other events | passed to Matter's handler unchanged, with its result returned to NimBLE | never passed to Matter |
| Matter's characteristics | Matter's callback, unchanged | refused with "not permitted" before Matter's callback runs |
| The vendor's characteristics | refused with "not permitted"; the provider is not called | the vendor session |

The coordinator registers the Matter service first and checks the owner
before dispatching attribute callbacks. If the controller reports a
connection within 100 ms of an advertising switch, the coordinator waits
for a characteristic read, write or subscription to identify the service.
It defers Matter notification and FE95 session creation until then.
An unresolved link closes after 15 seconds.

Each FE95 session has a generation number. Authentication completions and
notifications must match the live generation and connection. Disconnection,
revocation or reuse of a handle clears authorization and subscriptions.

## Scope and compatibility

The service accepts initial setup only. Use Matter Network Commissioning
for subsequent Wi-Fi changes where supported. The BLE service stores
neither transient bind keys nor the supplied time zone name and does not
act as a Bluetooth gateway.

An earlier [phone trial](../CHANGELOG.md) registered a development board
over FE95 and joined Wi-Fi. That exercise covered registration and setup.
Cloud enrollment, concurrent commissioning and radio performance on each
product have separate dependencies. See [BLE resource usage](BLE_SIZE_STUDY.md)
and [validation](VALIDATION.md).
