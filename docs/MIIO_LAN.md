# MIIO LAN and local signed OTA

This version implements authenticated MIIO LAN and a local signed OTA route. It does **not**
itself implement Xiaomi Cloud login or Xiaomi BLE enrollment. Version 0.6.0 adds a separate
[experimental OTS client](XIAOMI_CLOUD.md) using this dispatcher; BLE enrollment remains unfinished. On a real 3H
(2026-12-11) the LAN service answered MIIO requests and an update over the LAN installed this firmware.

## Identity and shared Wi-Fi

All transports use the ESP32 station already owned by Matter. The LAN adapter does not create
another Wi-Fi driver, reconnect loop, NimBLE host or credential store. The broker applies and reads back the radio country; `deployment_region.h` is the table of
the Cloud regions one image serves, each with its radio country, and derives the OTS host
([XIAOMI_CLOUD.md](XIAOMI_CLOUD.md), "Regions"). The broker journal owns regional metadata;
there is no second `xiaomi_cfg` persistence path. A region value does not establish a Cloud
connection. An unknown region and a radio country that is not the region's are each rejected
with a named regional-policy diagnostic. `miIO.info` does not report the region.

The unit's Xiaomi identity is the enrollment record: namespace `xiaomi` in the device record
range ([STORAGE_MAP.md](STORAGE_MAP.md)), with the genuine `mac`, `did` (uint64) and `lan_token`
(16 bytes). On a unit that ran the stock firmware, the first start creates it from the chip's
eFuse identity and the stock settings in `minvs` ([STORAGE_MAP.md](STORAGE_MAP.md), "What `minvs`
holds", issue #24); a unit with neither keeps LAN disabled. The runtime compares
the stored MAC to the ESP32 station MAC. Missing/invalid/mismatched identity disables LAN without
disabling Matter. A token is not a cloud PSK or a Matter passcode.

The application binary is common to all purifiers; their records differ. Reboot and OTA preserve
the record and the LAN token. A factory reset (the vendor command, or `restore` from a stock MCU)
keeps DID, MAC and region, **replaces the LAN token** with a new random one and removes the
owner's Xiaomi account id and Cloud switch, so the Cloud client stays off afterwards; it does not
tell the Xiaomi Cloud to unbind the device ([STORAGE_MAP.md](STORAGE_MAP.md)). LAN then answers
the new token only. Discovery never returns it; an administrator of a Matter fabric reads it
with the vendor commands ArmLanToken and ReadLanToken
([LIFECYCLE_RECOVERY.md](LIFECYCLE_RECOVERY.md), "Learning the new token").

## The token across provisioning and reset

Issue #20. **The stock firmware draws a new LAN token when it leaves the unconfigured state.** It
draws one at the first start, when none is stored, and again each time the network starts as a
station after it last started as an access point, that is, when a unit that was waiting for its
set-up is given a network. A restart on a configured network keeps the token, and so do OTA and
the factory reset itself: the reset deletes the network, the account, the offset from UTC, the
region and the Bluetooth registration, and the new token comes with the set-up that follows. A new
token is a digest of random bytes, the uptime and a per-unit secret, kept as 32 hexadecimal
characters with the Cloud configuration. While the unit waits for its set-up it answers the hello
packet with its token; once configured it answers with 16 bytes of 0xff. It reports the token in
its `miIO.info` and `_otc.info` answers, which is how its Cloud, and through it Xiaomi Home, learns
it. The Bluetooth registration and login use their own 12-byte token and leave this one alone.

This firmware draws its new token at the factory reset instead of at the set-up after it:

| Transition | Stock | This firmware | Tested by |
|---|---|---|---|
| Restart | kept | kept: read from the journal | `tests/wifi_broker_platform_test.cpp`, `TokenRenewal` |
| OTA | kept | kept: an update writes neither the journal nor the record | not tested on its own |
| Matter commissioning, network changes | (none) | kept: the broker refuses a Matter candidate that changes the enrollment | `tests/wifi_broker_test.cpp`, `EnrollmentAndRemoval` |
| Factory reset | kept until the next set-up | **replaced** by a new random token, record first | `TokenRenewal` |
| Xiaomi set-up of an unconfigured unit | **replaced** | kept: the set-up candidate carries the committed token, and the broker refuses one that changes or drops it | `EnrollmentAndRemoval`; `XiaomiSetup` in the platform test |
| The Cloud's unbind (`miIO.restore`) | kept until the next set-up | kept ([XIAOMI_CLOUD.md](XIAOMI_CLOUD.md), "Unbinding") | `XiaomiSetup` |
| Bluetooth registration or login | kept | kept: nothing derives a token from them | `tests/xiaomi_ble_session_test.c` |

Both firmwares give a unit that changes hands through a factory reset a token its former owner
does not know; the stock one at the set-up, this one at the reset. The difference shows on two
paths only: a unit set up for the first time keeps the token of its enrollment record, and a unit
whose network was removed from Matter, not by a factory reset, keeps its token through the
set-up that follows. On the stock unit the Cloud's unbind removes the network, so the set-up after
it draws a new token; here the unbind keeps the network, and the set-up needs a factory reset
or the removal of the network first.
The new token reaches the Cloud in the next
`_otc.info`, as the stock one does, and an administrator of a Matter fabric reads it with the
vendor commands. `miIO.info` on the LAN does not report it, and discovery never returns it: the
wire layer answers the hello packet without the token, as a configured stock unit does.

## Wire and RPC scope

UDP/54321 uses the MIIO 0x2131 framing, big-endian 64-bit DID, token-derived AES-CBC/PKCS#7 and
MIIO MD5 authenticator. The existing stock OTU encoder corroborates the full 8-byte DID at
wire offsets 4..11; older clients commonly label its zero high word as an unknown field.
The authenticator is checked before decryption/JSON dispatch. Discovery never returns the token.
A random per-boot clock origin, ±30-second timestamp window and bounded 120-second packet cache
prevent routine retransmissions from re-executing commands. A repetition is the same datagram:
the most recent reply can be retransmitted; an older duplicate is answered again when its method
only reads (`miIO.info`, `get_properties`, `miIO.get_ota_state`, `miIO.get_ota_progress`: two
python-miio processes started in the same second send the same first `miIO.info`), and any other
receives an explicit error. A request
id used again in a new datagram is a new request, because clients count their ids from 1 each
time they start (python-miio, and through it `miiocli`, in every process); a datagram older than
the 30-second window is not answered at all, so the cache outlives every datagram it could still
admit. Cache capacity is 64 accepted requests per active 120-second window. Discovery answers
every hello within an eight-reply per-second budget for all peers; the answer is no larger than
the hello. These bounds are implementation limits, not a rate guarantee under arbitrary packet
flooding.

Datagrams are bounded to 2080 bytes (2047 JSON bytes). JSON nesting and duplicate keys are
checked. Supported methods:

| Method | Behavior |
|---|---|
| `miIO.info` | Six fields: `model`, `fw_ver`, `hw_ver`, `mac`, `life` (uptime in seconds) and `boot`, the state of the boot health check ([BOOT_HEALTH.md](BOOT_HEALTH.md)): `confirmed`, or `trial-` (the image can still be given up) or `kept-` (it cannot: there is nothing to go back to) followed by what it lacks: `local`, `network`, `request`, or `confirming` (nothing is missing and the confirmation has not succeeded yet; not confirmed). No token/key disclosure |
| `get_properties` | Up to 15 properties, split into at most eight-property UART batches; successful values follow matched GET completion; each item carries its own code, see "Properties" |
| `set_properties` | Up to 15 properties, split the same way; each item carries the matched STM32 status, never queue admission as success; see "Properties" |
| `action` | One action without arguments, relayed to the MCU. The answer carries the matched STM32 status; see "Actions" |
| The update request (`app_url`) | Start an authenticated local update of the application; parameters described below |
| `miIO.get_ota_state` | `idle`, `downloading`, `installing`, or `failed`; for an MCU image while one is on its way or failed last |
| `miIO.get_ota_progress` | Download percentage; during the transfer to the MCU, its percentage |
| The update request with `mcu_url` | Store an MCU image and, on request, offer it to the STM32. LAN only, and only in the image for an MCU that runs this project's firmware; see "MCU images" |
| `mcu.install` | Offer a stored MCU image to the STM32: this project's firmware, or the stock backup. LAN only |
| `mcu.get_update` | State, progress and result of the last MCU job, and what is stored. LAN only |
| `matter.get_onboarding` | The unit's Matter onboarding payload. Stock partition layout only, LAN only; see below |
| `matter.reset_onboarding` | Replace the onboarding values by new ones drawn at the next start; the unit restarts. LAN only; see below |
| An authenticated owner update while the other slot holds Xiaomi Stock | Submitted to normal image checks; installation overwrites that slot and removes the immediate `boot.select_other` route to Stock. An existing backup remains the recovery source |
| `boot.select_other` | Start the image of the other application slot (the stock firmware, or this project's previous image); the unit restarts. LAN only; see below |
| `diag.get` | The diagnostic journal kept across software restarts: `{"part":"events"}` or `{"part":"log","offset":n}`. LAN only; docs/DIAG_JOURNAL.md |

Per-property `did` is an opaque printable-ASCII correlation string up to 32 characters. It is
echoed unchanged (`2-2`, `set-2-2`, mapping names, etc.); it is separate from the device DID in
the authenticated packet header. Duplicate property addresses are rejected. LAN writes use the
same UART queue and manual-priority path as other application control. Local completion IDs never appear on the STM32 wire and
observed requests cannot be coalesced away by later writes.

### Properties

Parity with the stock module ([DECISIONS.md](DECISIONS.md), 2026-12-08): over MIIO every read,
write and action is relayed to the MCU, which owns the properties and answers each item with its
own code ([rust-rewrite/MIIO_PARITY.md](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/MIIO_PARITY.md), "Codes"). The ESP32 does
not hold a request to a list of its own: the 57 properties of the controller, the motor
favourite `10:7`, the filter lifetime `9:1` and every other writable one reach it. The codes a
caller sees are the controller's:

| Code | Meaning |
|---:|---|
| 0 | accepted; for a read, the value follows |
| -4001 | read of a property the controller does not list |
| -4002 | write of PM2.5 `3:6`, or of the filter use `9:2` without a filter tag |
| -4003 | write or action the controller does not handle (the filter reset `4:1` included) |
| -4004 | the controller has no value now, or no matched answer came within 5 seconds |
| -4005 | value refused; also given by the ESP32 to a value the UART line cannot carry (not a JSON scalar, or longer than 127 characters) |

The ESP32 itself answers an item only when its value cannot be spelled on the UART line (-4005,
`miot_map_refusal()`); nothing reaches the MCU for that item and the rest of the request goes on.
Matter's own view stays on the curated types of
[MIOT_PROTOCOL.md](MIOT_PROTOCOL.md): a favourite `10:10` of 15 (a favourite speed `10:7` that is
not one of the 15 steps) is shown to MIIO callers and leaves Matter's speed unknown.

**Stock client helpers:** unmodified python-miio `AirPurifierMiot.status()` first writes
`aqi_realtime_update_duration` (`13:9=5`). The write is accepted for 0..65534 and sent to the
STM32 as given, with its matched status as the answer. The internal AQI heartbeat keeps writing
`13:9=60` every 60 seconds, so a caller's value stands for 60 seconds at most
([DECISIONS.md](DECISIONS.md)). Written alone, it does not count as a manual control: a status
poll does not hold off the automation. Every MCU is on MIIO: whether this project's MCU
firmware takes `13:9` is that firmware's answer, passed back as it comes.
Fifteen-property reads and opaque correlation labels are supported. `set_favorite_rpm` (a write
of `10:7`) and `set_favorite_level` (`10:10`) both reach the controller. A `10:7` of 300-2200 rpm
goes to it as the speed of the nearest of its 15 favorite speeds (main/favorite_speed.h), so the
MCU, its saved speed and Matter's SpeedSetting stay on one of them; the answer is the
controller's. This is
not a claim that every stock application method, high-level client helper or Mi Home screen is
compatible: no client has been run against a unit.

## Actions

```json
{"id": 1, "method": "action", "params": {"did": "call-8-1", "siid": 8, "aiid": 1, "in": []}}
```

```json
{"result": {"did": "call-8-1", "siid": 8, "aiid": 1, "code": 0, "out": []}, "id": 1}
```

- `siid` and `aiid` are required. `did` is the same optional correlation label as for
  properties; without it the answer carries the device identifier.
- `in` may be left out or be an empty array. An action with arguments is refused with
  `-32602`: the UART engine sends argument-free actions only, and no published action has any.
- Every action is relayed, as the stock module relays it ([DECISIONS.md](DECISIONS.md),
  2026-12-08): the controller handles `8:1` toggle and `8:2` toggle-mode and answers any other,
  the filter reset `4:1` included, with `-4003`.
- A relayed action is one UART transaction (`down action 8 1`). `code` is the status the
  STM32 matched to it, 0 for success; `-4004` when no matched answer came within 5 seconds.
  `out` is always empty: the published actions have no output values, and values an MCU
  would return are not passed on.
- It takes manual priority like a write, and after a toggle the power state is read again
  before the firmware's own toggle logic relies on it.
- The Cloud session reaches the same handler.

The controller's firmware answers every action with a status line, never an `error` line
([rust-rewrite/MIIO_PARITY.md](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/blob/main/docs/rust-rewrite/MIIO_PARITY.md)). Not known without a unit: whether
the stock module's answer has this shape.

## Method inventory

Issue #19. The stock firmware registers these methods for LAN and Cloud requests, besides the
MIoT ones: `miIO.info`, its update requests, `miIO.get_ota_state`,
`miIO.get_ota_progress`, `miIO.handshake`, `miIO.help`, `miIO.config_router`,
`miIO.config_router_safe`, `miIO.disable_local_restore`, `miIO.get_disable_local_restore`,
`miIO.dyna_params`, `miIO.ncinfo`, `miIO.migration`, `miIO.bind_stat`, `miIO.redirect`,
`miIO.restore`, `miIO.reboot`, `miIO.iperf_client`, `miIO.ble_gateway_enable`,
`miIO.bleStartSearchBand` and `miIO.bleGetNearbyBandList`, and in a second table `user.bind_key`
and `user.hello`. The table
gives the decision for each, and for what clients send to this model.

| Method | Sent by | Decision |
|---|---|---|
| `miIO.info` | every client, as its first request | Implemented, with this firmware's six fields. The stock firmware's fields (network, access point, MCU version) are not reproduced; a client tells the two firmwares apart by this |
| `get_properties`, `set_properties` | MIoT clients | Relayed to the MCU, each item with the controller's code; see "Properties" |
| `action` | MIoT clients | Relayed to the MCU, the controller's code in the answer; arguments refused |
| The update request, `miIO.get_ota_state`, `miIO.get_ota_progress` | update helpers of clients | Implemented with this project's parameters and policy, below |
| `miIO.config_router`, `miIO.config_router_safe` | Wi-Fi configuration helpers of clients | Refused as unknown methods. The station's credentials belong to the Wi-Fi broker: Matter's network commissioning, or the Bluetooth LE set-up ([WIFI_BROKER.md](WIFI_BROKER.md)) |
| `miIO.handshake`, `miIO.help` | the stock firmware's own tools | Refused as unknown methods: the hello packet is answered by the wire layer, and the list of methods is this table |
| `miIO.disable_local_restore`, `miIO.get_disable_local_restore` | the vendor's application | Refused: a factory reset from the purifier stays possible, as the recovery of a unit whose owner is gone ([LIFECYCLE_RECOVERY.md](LIFECYCLE_RECOVERY.md)) |
| `miIO.dyna_params`, `miIO.ncinfo`, `miIO.migration` | the Cloud | Refused on the LAN; the Cloud session's reports are issue #21 |
| `miIO.iperf_client` | the vendor's diagnostics | Refused: the unit does not generate traffic on request |
| `miIO.ble_gateway_enable`, `miIO.bleStartSearchBand`, `miIO.bleGetNearbyBandList` | the vendor's application, for its Bluetooth gateway | Refused: this firmware is not a Bluetooth gateway; its NimBLE host serves Matter and the vendor's own service ([XIAOMI_BLE.md](XIAOMI_BLE.md)) |
| `get_prop`, `set_power`, `set_mode` and the other methods of the older, pre-MIoT purifier models | clients talking to those models | Refused as unknown methods; out of scope, python-miio drives the mb3 through the three MIoT methods |
| `miIO.bind_stat`, `user.bind_key` | the Cloud, at binding | Implemented: `["ok"]`, as stock ([XIAOMI_CLOUD.md](XIAOMI_CLOUD.md), "Unbinding") |
| `miIO.restore` | the Cloud, when the owner removes the unit | Implemented for the Cloud: the account is forgotten and the unit restarts; from the LAN -30020, as stock |
| `miIO.reboot` | the Cloud and the vendor's application | Implemented: `["ok"]`, restart 4 s later |
| The Cloud's install request, `miIO.redirect`, `user.hello` | the Cloud | Refused as unknown methods |
| `_otc.*` | the Cloud session, not LAN clients | [XIAOMI_CLOUD.md](XIAOMI_CLOUD.md), [XIAOMI_BLE_WIFI_PLAN.md](XIAOMI_BLE_WIFI_PLAN.md) |
| `matter.*`, `mcu.*`, `boot.*` | this project's tools | This project's own, below |

A refused method gets `{"error": {"code": -32601, "message": "Method not implemented"}}`. The
code is the JSON-RPC one for an unknown method. Which code and words the stock firmware uses
for an unknown method is not known here.

**One request at a time.** The dispatcher serves one request, from the LAN or the Cloud, and
the UART engine has one request on the wire. A request that arrives while another is served is
answered `-32000` at once. Whether the stock firmware accepts more is not known, and nothing was
changed here ([DECISIONS.md](DECISIONS.md)).

## Matter onboarding payload (`matter.get_onboarding`)

A unit on the stock partition layout draws its own Matter passcode at its first start
([FACTORY_DATA.md](FACTORY_DATA.md)); nothing is printed on it. This method is how its owner
reads the payload to commission it. No parameters.

```json
{"id": 1, "method": "matter.get_onboarding"}
```

```json
{"result": {"qr": "MT:634J0GSY00KA0648G00", "manual": "34970112332", "discriminator": 3840,
            "commissioned": false, "fabrics": 0}, "id": 1}
```

(The example is the published test pair of the Matter SDK, passcode 20202021, not a unit's.)

| Field | Meaning |
|---|---|
| `qr` | The text of the QR code: show it as a QR code, or paste it into a commissioner that accepts the text |
| `manual` | The 11-digit manual pairing code, without grouping |
| `discriminator` | The 12-bit discriminator the unit advertises |
| `commissioned`, `fabrics` | Whether the unit has at least one fabric, and how many |

Rules:

- **Authenticated LAN callers only.** The request must decrypt and verify with the unit's LAN
  token and carry a timestamp inside the unit's 30-second window, like every other method; a
  request that fails either gets no answer at all. A repeated datagram gets the stored answer of
  the previous request or the "repeated request id" error, and the payload is not read again for
  it.
- **Never from the Cloud.** The Cloud session calls the same dispatcher without a LAN peer, and
  for it the method does not exist: the answer is the "Method not implemented" error of an
  unknown method, and the record is not read.
- **Never in discovery or `miIO.info`.** The hello reply is the 32-byte header; `miIO.info` has
  the six fields listed above.
- **Only with a readable record.** If the unit's factory record cannot be read, the method
  answers "Method not implemented".
- **Still readable after commissioning.** The holder of the token is taken to be the owner, who
  may need the code again (another ecosystem that wants the original code, a reset of the
  controller). What a leaked token then means is in
  [SECURITY_NOTES.md](SECURITY_NOTES.md). The passcode only opens the unit while a commissioning
  window for it is open: after a start without a fabric (the stack opens one by itself, for a
  limited time; a factory reset, which a stock MCU's `restore` asks for, ends in such a start),
  for 300 seconds after the last fabric is removed, and when a window is opened with the vendor
  command or by an administrator in basic mode.
- The payload is read from flash for each answer and is not kept in memory by the firmware
  afterwards; the encrypted answer stays in the one-entry retransmission cache until the next
  request.

### New onboarding values (`matter.reset_onboarding`)

```json
{"id": 2, "method": "matter.reset_onboarding", "params": {"confirm": "34970112332"}}
```

```json
{"result": {"fabrics": 0, "restart": 4}, "id": 2}
```

The unit marks its factory record, closes an open commissioning window, answers, and restarts
`restart` seconds later. The next start draws a new passcode, discriminator, salt and unique id
inside its entropy bracket and makes them the record ([FACTORY_DATA.md](FACTORY_DATA.md),
"Replacing the record"). The answer does not include the old or the new values; read the new
ones with `matter.get_onboarding` after the restart. The Matter fabrics, the WLAN and the
enrollment stay.

| Argument | Meaning |
|---|---|
| `confirm` | Required: the current manual pairing code, as `matter.get_onboarding` gives it |
| `keep_fabrics` | `true` is required when the unit has a fabric: the caller's statement that the fabrics stay (they always do) |

| Refusal | Code | Changed |
|---|---|---|
| `confirm` missing or not a string, `keep_fabrics` not a boolean | -32602 | nothing |
| `confirm` is not the current manual code | -32602 | nothing |
| Commissioned, without `keep_fabrics: true` | -32602 | nothing |
| The image is on trial or kept ([BOOT_HEALTH.md](BOOT_HEALTH.md)) | -32000 | nothing |
| An update or an MCU job is running | -32000 | nothing |
| No restart can be admitted now (UART busy, recovery, another lifecycle action within 30 s) | -32000 | nothing |
| The mark could not be written | -32000 | the unit restarts with its record unchanged |
| From the Cloud, or without a readable record | -32601 | nothing |

If the start after the restart has no entropy, the unit keeps its values and tries again at
every start. `tools/matter-onboarding.py --reset` waits
for the restart and report that case.

### The other application slot (`boot.select_other`)

```json
{"id": 3, "method": "boot.select_other", "params": {"image": "stock"}}
```

```json
{"result": {"image": "stock", "version": "<the other image's version text>", "restart": 4}, "id": 3}
```

`image` names what the caller expects in the other slot: `stock` (an image of another project,
taken to be the manufacturer's) or `previous` (an image of this project). The firmware tells the
two apart by the project name in the other image's descriptor. It writes `otadata` to select the
other slot, answers, and restarts `restart` seconds later. Nothing is erased. What happens after
that, and what the stock firmware is known to do with this project's records, is in
[BOOT_HEALTH.md](BOOT_HEALTH.md), "Back to the other image on request".

| Refusal | Code | Changed |
|---|---|---|
| `image` is not `stock` or `previous` | -32602 | nothing |
| The other slot holds an image of the other kind | -32602 | nothing |
| `stock` asked, and the other slot holds another project's image that is not the one recorded at the first start (or nothing was recorded), without `"force": true` | -32602 | nothing |
| An update or an MCU job is running | -32000 | nothing |
| The image is on trial or kept: it is not known to be reachable, and its own rule decides | -32000 | nothing |
| The other slot holds no bootable image (`boot_image_bootable`) | -32000 | nothing |
| No restart can be admitted now | -32000 | nothing |
| `otadata` could not be written | -32000 | the unit restarts on the same image |
| From the Cloud | -32601 | nothing |

Reference client, standard library only:

```sh
tools/matter-onboarding.py --address 192.168.1.50 --token 00112233445566778899aabbccddeeff
```

It contacts the given address with the given token and nothing else, prints the QR text and the
manual code (grouped 4-3-4), or the answer as JSON with `--json`. The protocol code is `tools/miio_lan.py`. The token on a command line is
visible to other processes of the same machine while the tool runs. CI runs it only against
`tests/miio_lan_loopback.cpp`, the firmware's wire codec, replay rules and dispatcher behind a
UDP socket on the loopback address; the receive loop of `main/miio_lan.cpp` itself is not
host-tested, as before.

**Not usable yet on a real stock unit:** the LAN service needs the unit's Xiaomi identity in the
enrollment record, and importing it from the manufacturer's records is a later stage.

## MCU images

Only in the image built for a product whose MCU runs this project's firmware; elsewhere the
three requests below do not exist. What happens behind them is in
[MCU_UPDATE.md](MCU_UPDATE.md). The caller must be authenticated with the unit's LAN token and
must host the image itself, exactly as for the application's update below; the Cloud cannot
send any of them.

```json
{"mcu_url": "http://192.168.1.10:8000/app-3h.signed.slot.bin",
 "file_sha256": "<SHA-256 of the file, 64 hexadecimal digits>",
 "install": 1}
```

| Parameter | Meaning |
|---|---|
| `mcu_url` | Where the image is, on the caller's own address. `app_url` must not be in the same request |
| `file_sha256` | The digest the content must have. Nothing is kept that does not have it |
| `install` | 1: offer the image to the STM32 once it is stored. 0: store it only |
| `mcu_kind` | `app` (default): this project's MCU firmware as a slot image. `stock`: the backup of the unit's stock MCU firmware as a slot image. `eeprom`: the backup of its EEPROM, 8192 bytes, never installed |
| `replace` | `true`: a stored backup may be replaced by different content. Without it a backup, once stored, is kept |
| `without_backup` | `true`: offer this project's firmware although no stock backup is stored. The owner's statement that the way back is given up |

The reply is `["ok"]` when the job has started; its course is read with `miIO.get_ota_state`
and `miIO.get_ota_progress`, as for the application's update, one update at a time.
`mcu.install` takes `{"image": "app"}` or `{"image": "stock"}`, and `without_backup` as above:
it offers what is stored, and with `stock` it is the way back to the manufacturer's MCU
firmware. `mcu.get_update` answers:

```json
{"state": "idle", "progress": 100, "result": 0, "boot": 4, "app": 50180, "stock": 205316, "eeprom": 8192}
```

`app`, `stock` and `eeprom` are the lengths of what is stored and verifies at this moment, 0
for an absent slot; they are left out while a job runs. `boot` is what the MCU started after
the last install's transfer, watched for up to 60 s while the job stays `installing`
([MCU_UPDATE.md](MCU_UPDATE.md), "After the transfer"):

| `boot` | Meaning |
|---:|---|
| 0 | no transfer reached its end |
| 1 | transferred; nothing heard from the MCU yet |
| 2 | transferred; nothing heard from the MCU within 60 s |
| 3 | a firmware answers; that it is the image sent is not shown. The stock firmware reports no image, so this is what the way back can show at best; for this project's firmware it means no report of its own came |
| 4 | this project's firmware, armed after the transfer, reporting in 91:4 and 91:5 the length, CRC and version of the image sent ([MIIO_EXTENSIONS.md](MIIO_EXTENSIONS.md) section 7) |
| 5 | another firmware answers: another version or running image, or this project's firmware still armed after the way back |

`result` is that of the last job:

| `result` | Meaning | The MCU |
|---:|---|---|
| 0 | done: stored; for an install, the bootloader acknowledged the end of the transfer | see `boot`: the end of the transfer does not say what runs |
| 1 | another update or the MCU link holds the unit | untouched |
| 2 | download failed: no connection, no answer, a length the slot does not take, or time ran out | untouched |
| 3 | what the URL serves does not start like the image asked for | untouched |
| 4 | the flash could not be erased or written | untouched |
| 5 | the content does not have the digest given, or is not a whole image | untouched |
| 6 | a backup is stored and the request did not say `replace` | untouched |
| 7 | no stored image verifies, or no stock backup beside this project's firmware | untouched |
| 8 | a transfer was cut short less than 90 s ago | see that transfer |
| 9 | the MCU did not take the update | runs as before |
| 10 | the bootloader never asked for the image | runs as before |
| 11 | the transfer started and did not finish | starts its old firmware when the bootloader's window closes |
| 12 | every block was taken, the end of the transfer was not acknowledged | installs the image at its next start |
| 13 | this project's MCU firmware is not signed with the key this ESP32 image trusts; nothing was stored | untouched |
| 14 | the way back: the MCU's EEPROM is not shown equal to the stored backup (different, no backup, not asked or not answered), and the request did not say `without_backup` | runs as before |

These three requests are this project's own; nothing here claims to match the manufacturer's
firmware.

## One-boot application backup

On 0.9.1 the owner can explicitly request `miIO.xdumper` with the same LAN URL,
`file_md5` and `install` fields documented below. Select the **matching**
`xdumper-matter-ota.bin`. This operation requires a local authenticated caller.
The signed application descriptor must be `xdumper-matter` and the package
version must equal the running version. A pending trial still reserves its
rollback slot. Once the trial is confirmed, both `miIO.xdumper` and `miIO.ota`
can overwrite the inactive slot without `replace_stock`. If that slot holds
the original firmware, overwriting it removes the local path back to Xiaomi.
Keep a verified backup before any replacement.

The companion exports the full post-restoration SPI flash and readable eFuse
registers after BLE authentication. The backup may include private settings.
Maintenance leaves the installed Matter version record in place. The normal
`miIO.ota` operation below remains a strictly increasing product update.
See [OTA packages](OTA.md#one-boot-matter-backup) for the file names.

## Authenticated local OTA

Example RPC parameters (the transport must already authenticate with this unit's LAN token):

```json
{
  "app_url": "http://192.168.1.10:8000/airpurifier_3h_matter-ota.bin",
  "file_md5": "<MD5 of the complete Matter OTA container>",
  "install": 1
}
```

Serve the same **Matter OTA container** used by the Matter OTA Provider, containing the retained-
key signed application. A raw app, stock/full-flash image or unsigned image is not accepted.
`file_md5` is only the legacy transfer check; authorization and firmware trust do not depend
on MD5 alone. Update requests from the Cloud are rejected before starting a downloader.
The HTTP origin must equal the authenticated UDP caller's literal IPv4 address. Run the LAN
client and HTTP image server on the same host; an arbitrary third-party LAN service cannot be
selected as the target.

This LAN downloader accepts literal RFC1918 IPv4 HTTP URLs on the authenticated caller,
with optional ports and a path. It does not support DNS, HTTPS, redirects, chunked/compressed bodies, userinfo, or arbitrary
cloud URLs. One nonblocking HTTP reader owns connect, headers and body under a five-minute
absolute deadline plus a five-second inactivity bound. Headers are capped at 2047 bytes and
must contain one valid Content-Length with HTTP 200. The OTA container additionally binds:

- fixed magic/total/header lengths and bounded TLV;
- expected VID/PID, numeric version and corresponding SemVer string;
- strict increase over the running Matter numeric version and any applicability bounds;
- payload size, SHA256, application descriptor project/version and retained ECDSA signature.

Download owns the shared maintenance lease. Control continues during download; Apply waits
up to 15 seconds for idle UART, pauses RPC/heartbeat, selects the validated slot and restarts.
Failures abort the candidate and release the lease. Before slot selection, both OTA routes
persist the signed candidate project/version and strictly increasing numeric target. Candidate
startup must pass the Matter/local STM32 readback gate; otherwise the application returns the
unit to the previous slot ([BOOT_HEALTH.md](BOOT_HEALTH.md)). The persisted identity is not a
condition of that gate. Bootloader, partition table, NVS and eFuses are never OTA targets.

## Evidence and remaining work

The onboarding method is covered by `tests/miio_rpc_test.cpp` and, through the reference client,
`tests/matter_onboarding_client_test.py`. `action` and the `13:9` write are covered by
`tests/miio_rpc_test.cpp` against a fake MCU link and by `tests/miot_map_3h_test.c` down to the
UART line. Issue #19 is closed by the relay ([DECISIONS.md](DECISIONS.md), 2026-12-08); what
only a unit can show is kept here:

1. The stock firmware's LAN method list and its error for an unknown or refused method.
2. What `action 8 1` and `action 8 2` do in each state, and the shape of the stock answer to
   `action`.
3. What `13:9` does on this MCU: the effect of the client's 5 against the heartbeat's 60.
4. Whether the stock firmware serves more than one request at a time.
5. python-miio `AirPurifierMiot` status and control against a unit, end to end.

Host tests cover codec vectors, DID64, MIC/token/header mutations, packet bounds, replay/time
windows, URL/version policy, tracked completion/coalescing/expiry, and RPC correlation/batching
using fake UART dependencies. A loopback-only synthetic HTTP source tests framing rejection and
slow-header/body absolute deadlines. This fixture contacts no purifier or backend.

Portable core coverage is gated at 80% per reported source. `rpc-coverage.txt/json` separately
report `xiaomi_rpc.cpp`: the fake-platform fixture exercises the shared dispatcher independently
of the UDP socket/NVS/task adapter. Neither coverage report represents ESP32 runtime heap/stack,
radio behavior or device interoperability. See [VALIDATION.md](VALIDATION.md) for the final native
image and review evidence.

Experimental Cloud OTS and the Wi-Fi transaction broker integrated with Matter's fail-safe
are implemented. Xiaomi BLE discovery/authentication and account UUID/bind_key enrollment
remain unfinished. See [MIIO_COEXISTENCE.md](MIIO_COEXISTENCE.md); physical interoperability
and provisioning are still unqualified.
