# miIO LAN and local signed OTA

The 0.9.2 ESP32 firmware serves authenticated miIO requests on the local
network. Xiaomi Cloud is optional. This page describes the **purifier**
dispatcher. The property and action examples use the **3H**. MJSTG1 FULL
has its own [MIoT mapping](../robot/docs/MIOT_RPC.md) and [update rules](../robot/docs/RVC_OTA.md).

These RPCs run over miIO. Standard Matter controllers use the
[exposed clusters](MATTER_FEATURES.md). A client that supports the
[manufacturer extension](MIIO_LAN_TOKEN_MATTER.md) can ask an existing
Matter administrator session for access to miIO. Subsequent local calls
use the device token independently of the Matter session.

## Identity and shared Wi-Fi

The [broker](WIFI_BROKER.md) manages the station and committed enrollment.
Initial migration can import compatible settings from `minvs` and the chip's
factory identity into the [device records](STORAGE_MAP.md). LAN requires a
valid device ID, matching station MAC and usable primary token. The device
keeps LAN disabled when identity checks fail. A configured region alone
does not establish a [Cloud session](XIAOMI_CLOUD.md).

## The token across provisioning and reset

| Operation | Device's primary miIO token |
| --- | --- |
| Boot, Wi-Fi change, OTA, BLE registration or Xiaomi setup | Preserve the saved value. BLE registration has its own state. |
| Matter commissioning | Leaves the token unchanged. Joining a fabric alone does not provision one. |
| Explicit request by a Matter administrator | Returns the existing device token. Only when absent, generates and persists one before returning it. No second LAN token is created. |
| Remove the Xiaomi account through Cloud | Preserves the token and local network. See [unbinding](XIAOMI_CLOUD.md#unbinding). |
| Local factory reset | Replaces an existing token. Clears Wi-Fi, Xiaomi account and Cloud opt-in. Keeps the device identity and region. |

The primary token also serves the Xiaomi integration when configured. It
authorizes local control and maintenance. Discovery and `miIO.info` never
publish it. Keep client storage and diagnostic output private.

## Wire and RPC scope

miIO uses UDP/54321 with `0x2131` framing and a big-endian 64-bit device
identifier at bytes 4–11. The receiver checks the authenticator before
decryption and JSON dispatch. A per-boot clock and ±30-second timestamp
window limit request lifetime.

The replay cache holds 64 accepted requests for 120 seconds. It compares
whole datagrams. The most recent reply can be retransmitted. Older duplicates
can repeat reads of `miIO.info`, `get_properties`, `miIO.get_ota_state` or
`miIO.get_ota_progress`. Other duplicates return an error. Reusing an RPC ID
in a new datagram is permitted. Discovery replies are limited to eight per
second across peers and never exceed the hello size.

Datagrams are bounded to 2080 bytes (2047 JSON bytes). JSON nesting and duplicate keys are
checked. Supported methods:

| Method | Behavior |
|---|---|
| `miIO.info` | Returns `model`, `fw_ver`, `hw_ver`, `mac`, `life` (uptime in seconds), [`boot`](BOOT_HEALTH.md), `mmfree`, `ipflag` and `miio_ver`. Includes `ap.rssi` and `mcu_fw_ver` when available. |
| `get_properties` | Up to 15 properties, split into at most eight-property UART batches; successful values follow matched GET completion; each item carries its own code, see "Properties" |
| `set_properties` | Up to 15 properties, split the same way; each item carries the matched STM32 status, never queue admission as success; see "Properties" |
| `action` | One action without arguments, relayed to the MCU. The answer carries the matched STM32 status; see "Actions" |
| `miIO.ota` (`app_url`) | Start an authenticated local update of the application; parameters described below |
| `miIO.get_ota_state` | `idle`, `downloading`, `installing`, or `failed`; for an MCU image while one is on its way or failed last |
| `miIO.get_ota_progress` | Download percentage; during the transfer to the MCU, its percentage |
| `miIO.ota` (`mcu_url`) | [3H only](#mcu-images). Store an MCU image locally and optionally install it. |
| `mcu.install` | 3H only. Install a stored project image or the backed-up STM32 firmware over LAN. |
| `mcu.get_update` | 3H only. State, progress and result of the last MCU job, and what is stored. LAN only |
| `matter.get_onboarding` | The unit's Matter onboarding payload. Stock partition layout only, LAN only; see below |
| `matter.reset_onboarding` | Replace the onboarding values by new ones drawn at the next start; the unit restarts. LAN only; see below |
| `miIO.xdumper` | Start a matching [one-boot backup](#one-boot-application-backup). LAN only. |
| `cloud.set_account` | Name the Xiaomi account of the unit, which then restarts. LAN only; see [binding over the LAN](XIAOMI_CLOUD.md#binding-over-the-lan) |
| `boot.select_other` | Start the image of the other application slot (the stock firmware, or this project's previous image); the unit restarts. LAN only; see below |
| `diag.get` | The diagnostic journal kept across software restarts: `{"part":"events"}` or `{"part":"log","offset":n}`. See the [local diagnostic journal](DIAG_JOURNAL.md) |

Per-property `did` is an opaque printable-ASCII correlation string up to 32 characters. It is
echoed unchanged (`2-2`, `set-2-2`, mapping names, etc.); it is separate from the device DID in
the authenticated packet header. Duplicate property addresses are rejected. LAN writes use the
same UART queue and manual-priority path as other application control. Local completion IDs never appear on the STM32 wire and
observed requests cannot be coalesced away by later writes.

### Properties

The purifier forwards supported requests over the [MCU link](MIOT_PROTOCOL.md).
The controller supplies a status for each item. Examples on the 3H include
favorite speed `10:7` and filter lifetime `9:1`. The available properties
and accepted ranges depend on the controller and product profile.

| Code | Meaning |
|---:|---|
| 0 | accepted; for a read, the value follows |
| -4001 | read of a property the controller does not list |
| -4002 | write of PM2.5 `3:6`, or of the filter use `9:2` without a filter tag |
| -4003 | write or action the controller does not handle (the filter reset `4:1` on 3H, Elite and Smartmi included) |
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
([MIOT_PROTOCOL.md](MIOT_PROTOCOL.md)). Written alone, it does not count as a manual control: a status
poll does not hold off the automation. Whether this project's MCU firmware takes `13:9` is that
firmware's answer, passed back as it comes.
Fifteen-property reads and opaque correlation labels are supported. `set_favorite_rpm` (a write
of `10:7`) and `set_favorite_level` (`10:10`) both reach the controller. A `10:7` of 300-2200 rpm
goes to it as the speed of the nearest of its 15 favorite speeds (main/favorite_speed.h), so the
MCU, its saved speed and Matter's SpeedSetting stay on one of them; the answer is the
controller's. Check client-specific methods against the inventory below.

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
- The 3H controller handles `8:1` toggle and `8:2` toggle-mode. Elite, 4 and
  4 Pro have `2:1` toggle, `9:1` next mode and `9:2` next manual level. Filter
  reset `4:1` exists on 4 and 4 Pro and needs a readable filter tag. Other
  actions return `-4003`. The other models set the used filter hours to 0
  instead, on `10:1` for the Elite and `9:2` for 3H and Smartmi.
- A relayed action is one UART transaction (`down action 8 1`). `code` is the status the
  STM32 matched to it, 0 for success; `-4004` when no matched answer came within 5 seconds.
  `out` is always empty: the published actions have no output values, and values an MCU
  would return are not passed on.
- It takes manual priority like a write, and after a toggle the power state is read again
  before the firmware's own toggle logic relies on it.
- The Cloud session reaches the same handler.

## Method inventory

This table covers the purifier's normal LAN and Cloud dispatchers. MJSTG1
accepts `miIO.config_router` through its separate [setup hotspot](../robot/docs/SOFTAP.md).

| Method | Sent by | Decision |
|---|---|---|
| `miIO.info` | Local and Cloud clients | Device, link and boot status as listed above. |
| `get_properties`, `set_properties` | MIoT clients | Relayed to the MCU, each item with the controller's code; see "Properties" |
| `action` | MIoT clients | Relayed to the MCU, the controller's code in the answer; arguments refused |
| The update request, `miIO.get_ota_state`, `miIO.get_ota_progress` | update helpers of clients | Implemented with this project's parameters and policy, below |
| `miIO.config_router`, `miIO.config_router_safe` | Wi-Fi configuration helpers of clients | Refused as unknown methods. The station's credentials belong to the Wi-Fi broker: Matter's network commissioning, or the Bluetooth LE set-up ([WIFI_BROKER.md](WIFI_BROKER.md)) |
| `miIO.handshake`, `miIO.help` | the stock firmware's own tools | Refused as unknown methods: the hello packet is answered by the wire layer, and the list of methods is this table |
| `miIO.disable_local_restore`, `miIO.get_disable_local_restore` | the vendor's application | Refused: a factory reset from the purifier stays possible, as the recovery of a unit whose owner is gone ([LIFECYCLE_RECOVERY.md](LIFECYCLE_RECOVERY.md)) |
| `miIO.dyna_params`, `miIO.ncinfo`, `miIO.migration` | the Cloud | Refused on LAN. See [Cloud reports](XIAOMI_CLOUD.md#reports-and-events). |
| `miIO.iperf_client` | the vendor's diagnostics | Refused: the unit does not generate traffic on request |
| `miIO.ble_gateway_enable`, `miIO.bleStartSearchBand`, `miIO.bleGetNearbyBandList` | the vendor's application, for its Bluetooth gateway | Refused: this firmware is not a Bluetooth gateway; its NimBLE host serves Matter and the vendor's own service ([XIAOMI_BLE.md](XIAOMI_BLE.md)) |
| `get_prop`, `set_power`, `set_mode` and the other methods of the older, pre-MIoT purifier models | clients talking to those models | Refused as unknown methods; out of scope, python-miio drives the mb3 through the three MIoT methods |
| `miIO.bind_stat`, `user.bind_key` | the Cloud, at binding | Implemented: `["ok"]`, as stock ([XIAOMI_CLOUD.md](XIAOMI_CLOUD.md), "Unbinding") |
| `miIO.restore` | the Cloud, when the owner removes the unit | Implemented for the Cloud: the account is forgotten and the unit restarts; from the LAN -30020, as stock |
| `miIO.reboot` | the Cloud and the vendor's application | Implemented: `["ok"]`, restart 4 s later |
| The Cloud's install request, `miIO.redirect`, `user.hello` | the Cloud | Refused as unknown methods |
| `_otc.*` | the Cloud session, not LAN clients | [XIAOMI_CLOUD.md](XIAOMI_CLOUD.md), [XIAOMI_BLE_WIFI_PLAN.md](XIAOMI_BLE_WIFI_PLAN.md) |
| `matter.*`, `mcu.*`, `boot.*` | this project's tools | This project's own, below |

Unknown methods return `-32601` (`Method not implemented`). The dispatcher
handles one LAN or Cloud request at a time. A concurrent request receives
`-32000`. The UART engine also has one request on the wire.

## Matter onboarding payload (`matter.get_onboarding`)

The purifier generates its own [setup record](FACTORY_DATA.md) on first
start. The LAN-only method takes no parameters and returns the fields below.
This RPC is separate from the Matter command for administrator access to miIO.

| Field | Meaning |
|---|---|
| `qr` | The text of the QR code: show it as a QR code, or paste it into a commissioner that accepts the text |
| `manual` | The 11-digit manual pairing code, without grouping |
| `discriminator` | The 12-bit discriminator the unit advertises |
| `commissioned`, `fabrics` | Whether the unit has at least one fabric, and how many |

The caller needs authenticated LAN access and a readable factory record.
Cloud requests and unavailable records return `-32601`. The encrypted
response remains in the single-response retransmission cache until the
next request. Neither discovery nor `miIO.info` returns the payload.

The payload remains available after commissioning. A controller needs an
appropriate [commissioning window](LIFECYCLE_RECOVERY.md) to use it.
Protect the pairing codes as well as the LAN token. See [security notes](SECURITY_NOTES.md).

### New onboarding values (`matter.reset_onboarding`)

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
for the restart and reports that case.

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
| The current image is still awaiting confirmation | -32000 | nothing |
| The other slot holds no bootable image (`boot_image_bootable`) | -32000 | nothing |
| No restart can be admitted now | -32000 | nothing |
| `otadata` could not be written | -32000 | the unit restarts on the same image |
| From the Cloud | -32601 | nothing |

The [reference client](../tools/matter-onboarding.py) supports grouped
manual output and JSON. Treat output and process arguments as private.
CI exercises the firmware codec, replay rules and dispatcher through a
loopback UDP socket.

## MCU images

All five purifiers answer the same methods. The transfer itself works on the
models whose original bootloader protocol is known.

| Model | MCU update |
|---|---|
| 3H | Yes, see [the 3H controller](MCU_UPDATE.md) |
| 4 Pro | Yes, see [the 4 Pro controller](MCU_UPDATE.md#the-4-pro-controller) |
| Elite | No, `-32000`. Its original application receives the image itself, over another path. |
| 4 | No, `-32000`. The hand-over is not implemented in its controller firmware. |
| Smartmi | No, `-32000`. The way into its bootloader is not known. |
| MJSTG1 | No method. It keeps its original Amicro firmware. |

The caller must be authenticated locally and serve the image itself. The
Cloud cannot start this operation.

`miIO.ota` accepts MCU parameters in this form.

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
| `without_backup` | Applies only to installing the project's `app` image. If true, allow installation without a verified stock application in the local store. This removes the assurance of a local return path. |

A reply of `["ok"]` means the job started. Query `miIO.get_ota_state`
and `miIO.get_ota_progress` for progress. Only one update runs at a time.
`mcu.install` accepts `{"image": "app"}` or `{"image": "stock"}` to install
the corresponding stored application. Restoring stock requires its verified
application image. The [EEPROM backup](MCU_UPDATE.md#the-eeprom-on-the-way-back)
is optional and storage-only. Restoration neither compares it with the MCU
nor writes it to the MCU.

`mcu.get_update` returns `state`, `progress`, `result` and `boot`. While idle
or failed it also returns the verified lengths of `app`, `stock` and
`eeprom` in bytes. Zero means no verified image in that slot. After transfer
the job can stay in `installing` for up to 60 seconds while it checks
[what booted](MCU_UPDATE.md#after-the-transfer).

| `boot` | Meaning |
|---:|---|
| 0 | no transfer reached its end |
| 1 | transferred; nothing heard from the MCU yet |
| 2 | transferred; nothing heard from the MCU within 60 s |
| 3 | a firmware answers; that it is the image sent is not shown. The stock firmware reports no image, so this is what the way back can show at best; for this project's firmware it means no report of its own came |
| 4 | this project's firmware, armed after the transfer, reporting in 91:4 and 91:5 the length, CRC and version of the image sent ([MIIO_EXTENSIONS.md](MIIO_EXTENSIONS.md) section 7) |
| 5 | another firmware answers: another version or running image, or this project's firmware still armed after the way back |

Use `result` to interpret the last job separately from the observed boot state.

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
| 12 | every block was taken, the end of the transfer was not acknowledged | The image can still install at the next start. Check the running firmware. |
| 13 | this project's MCU firmware is not signed with the key this ESP32 image trusts; nothing was stored | untouched |

## One-boot application backup

On 0.9.1 and 0.9.2 the owner can explicitly request `miIO.xdumper` with the same LAN URL,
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

A normal `miIO.ota` request uses the authenticated LAN transport. Here is
a 3H application update.

```json
{
  "app_url": "http://192.168.1.10:8000/airpurifier_3h_matter-ota.bin",
  "file_md5": "<MD5 of the complete Matter OTA container>",
  "install": 1
}
```

Add `"same_version": true` to install the running version again, for example
a rebuilt image. The signature and product checks stay, and the image runs on
trial like any update. An older version is refused all the same. An application
without this option refuses the running version.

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

Download holds the shared maintenance lease. On purifiers, control continues
during download. Apply waits up to 15 seconds for idle UART, pauses RPCs
and heartbeat, selects the validated slot and restarts. A failed transfer
aborts the candidate and releases the lease. The trial image must pass
the applicable [boot health checks](BOOT_HEALTH.md).
Application OTA leaves the bootloader, partition table and eFuses unchanged.

For the robot's separate persistent OEM restore operation see
[MJSTG1 OTA](../robot/docs/RVC_OTA.md#replacing-or-restoring-the-oem-application).

## Test coverage

The host suite exercises the dispatcher, paired UART replies, onboarding,
replays and local downloads with test doubles and loopback sockets. A
previous 3H hardware run answered miIO requests and installed a local
update. A previous MJSTG1 FULL build answered LAN and Cloud queries after
setup. These observations apply to those paths and builds. See
[validation](VALIDATION.md) for the scope of automated checks.
