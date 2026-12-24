# Xiaomi Cloud and local control

Xiaomi Home can control an enrolled appliance through the regional OTS
service. Matter and [miIO LAN](MIIO_LAN.md) work locally without a Cloud
connection. Joining Matter, or asking a Matter administrator for local
miIO access, leaves Xiaomi account enrollment unchanged.

## Implemented behavior

| Operation | Device behavior |
| --- | --- |
| Connect | Use the saved account, device identity, primary token, region, IPv4 address and synchronized clock. The [service plan](SERVICE_LIFECYCLE.md) controls startup. |
| Authenticate | Negotiate TLS 1.2 on port 443. The client offers factory PSK and certificate-based ECDHE-ECDSA suites. Certificate authentication checks the embedded Mijia Root and the server name `Mijia Cloud`. |
| Log in | Send the product model, handle acceptance or the device challenge, then send `_otc.info`. Cloud readiness requires acknowledgement of login and metadata. |
| Control | Route supported MIoT reads, writes and actions through the product's RPC dispatcher. The MCU confirms physical operations. |
| Report | Upload current properties and supported events. See [reports and events](#reports-and-events). |
| Maintain locally | Matter onboarding payloads, local diagnostics, ESP32 downloads, XDUMPER and 3H MCU updates are outside the Cloud control interface. |

The [Cloud client](../main/xiaomi_cloud.cpp) sends account ID, device token,
firmware and hardware versions, model, uptime and product-specific link
metadata over the authenticated connection. The primary token is the same
one the device uses for LAN. See [administrator access](MIIO_LAN_TOKEN_MATTER.md)
for who can obtain it locally. Neither Xiaomi account passwords nor OAuth
tokens are part of that Matter operation.

## Session and timing

The application polls the transport, then services a pending Cloud request.
One command may be pending. Each [OTS record](../main/xiaomi_ots.h) carries
at most 2,039 payload bytes plus its eight-byte header. The
[session](../main/xiaomi_cloud_session.cpp) checks record types, sizes,
JSON shape and request IDs. It caches the latest reply when memory allows.
Other duplicate commands receive an error. After 64 unique commands it
rotates the session with a one-second drain period.

| Operation | Interval or deadline |
| --- | --- |
| TLS connect | 15 s. Wait for 16 KiB free heap including a contiguous 12 KiB block. Commissioning and updates take priority. |
| Login, optional challenge and initial metadata | 10 s for each response |
| Metadata refresh | Every 30 minutes, with a 10 s response deadline |
| Keepalive | Every 16 s, with a 45 s acknowledgement deadline |
| Session time sync | Every 60 s, with a 10 s response deadline. This estimate stays local to OTS. |
| Reconnect | Exponential delay from 3 to 300 s plus jitter, reset after a successful login and metadata exchange |

Loss of network or a change in committed enrollment closes the connection.
The client cancels queued work and discards stale responses. The next
connection uses the current broker snapshot. See [time synchronization](TIME_SYNC.md)
and [TLS diagnostics](SERVICE_LIFECYCLE.md#measuring-tls).

## Reports and events

Cloud uploads and Matter subscriptions are separate. Updating a Matter
attribute does not by itself generate a Xiaomi event. The Cloud reporter
reads the product's existing cache without scheduling additional MCU reads.

| | Property changes | Event occurrences |
| --- | --- | --- |
| Message | `properties_changed` with an array of DID, SIID, PIID and typed value | `event_occured` with DID, SIID, EIID and arguments, plus retry count, UTC timestamp and uptime tick |
| Storage | Latest value per mapped property, up to 32 entries | Four queued occurrences in order. A full queue drops the next arrival. |
| Batch | Up to eight properties and 1,367 bytes of JSON | One event, up to four arguments and 95 serialized argument bytes |
| Freshness | Purifier samples expire after 180 s. A desynchronized link suppresses reports. | Expires after 30 minutes. The queue lives in RAM and clears on restart. |
| Delivery | Acknowledgement commits the transmitted snapshot. A newer value remains eligible for the next batch. | Oldest first. After a failed event, a waiting property batch gets priority. |

The purifier accepts UART event occurrences independently of upload success.
[MJSTG1 FULL](../robot/docs/MIOT_RPC.md#optional-cloud-transport) accepts the
argument-free redraw event 7.e2 while online. Map points, cleaning records
and log strings stay local.

Only one upload awaits acknowledgement. Fresh properties are eligible again
on reconnect. Initial and successful uploads use a 1.1 s interval. A missing
reply after four seconds or a rejected report doubles the retry interval
up to 60 s. Acknowledgement restores the initial interval. Late replies
can cause duplicate event delivery. A Cloud reply alone cannot establish
that Xiaomi Home displayed a notification.

## Regions

The [region table](../main/deployment_region.h) selects one host and radio
country from the committed enrollment. Bootstrap uses `de` when no region
is specified. Each connection resolves its configured host.

| Region | OTS host | Wi-Fi radio country |
| --- | --- | --- |
| `de` (default) | `de.ots.io.mi.com` | `RO` |
| `i2` | `i2.ots.io.mi.com` | `IN` |
| `ru` | `ru.ots.io.mi.com` | `01`, the driver's world-safe setting |
| `sg` | `sg.ots.io.mi.com` | `01` |
| `us` | `us.ots.io.mi.com` | `US` |

The broker rejects inconsistent region and radio pairs. A purifier BLE
setup with an unsupported region keeps the prior radio policy and disables
Cloud. No fallback to a different region or remote UDP transport is used.

## Unbinding

Xiaomi Home account removal and local factory reset have different effects.

| Request | Effect |
| --- | --- |
| `miIO.restore` from Cloud | Request a restart in four seconds and ask the broker to clear the Xiaomi account, Cloud opt-in, BLE registration and UTC offset. Purifiers also [delete the account from the original settings](STORAGE_MAP.md#what-minvs-holds). Preserve Wi-Fi, region, LAN token and Matter fabrics. |
| `miIO.restore` from LAN | Reject with `-30020` on builds implementing Cloud unbind. |
| `miIO.reboot` on a purifier | Schedule a restart without clearing enrollment. |
| [Local factory reset](LIFECYCLE_RECOVERY.md) | Remove Wi-Fi, fabrics and account enrollment locally. Replace an existing LAN token. This sends no account-removal request to Cloud. |

On purifiers, `miIO.bind_stat` and `user.bind_key` acknowledge binding
notifications. The backend owns account binding. The client cannot infer
account ownership from those notifications or OTS readiness. For the
robot see [removing the device from Xiaomi Home](../robot/docs/MIOT_RPC.md#removing-the-device-from-xiaomi-home).

## Binding over the LAN

The holder of the LAN token can name the account that the appliance logs in
for. All five purifiers have this method. The Cloud cannot call it.

```json
{"id": 1, "method": "cloud.set_account",
 "params": {"uid": "<account number>", "region": "de", "gmt_offset": 7200}}
```

`uid` is a string of digits and `gmt_offset` is optional, in seconds. The
appliance answers `["ok"]`, saves the account, region, time offset and Cloud
switch, and restarts after four seconds. Wi-Fi, LAN token and Matter fabrics
stay. No answer and no log contains the account number.

This prepares the appliance only. The backend decides whether the account owns
it, and whether it accepts an appliance that was removed from Xiaomi Home
before has not been tested. Adding it in Xiaomi Home after a factory reset
remains the documented way.

MJSTG1 has no such method. It takes the account in its [setup hotspot](../robot/docs/SOFTAP.md).

## Per-device identity and activation

The [identity module](../main/xiaomi_identity.c) validates the factory
MAC, DID and device key together using the manufacturer's CRC. It uses
the original identity in place and leaves eFuses unchanged. The saved
LAN identity must agree with the factory identity. A missing or invalid
identity, absent account, disabled Cloud or unusable token prevents startup.

First migration can retain compatible settings from an enrolled appliance.
For new enrollment see [purifier BLE and robot SoftAP setup](XIAOMI_BLE_WIFI_PLAN.md).
A Matter-only appliance can stay offline from Xiaomi indefinitely.

## Compatibility and test coverage

Earlier hardware runs established a Cloud connection on a 3H and exercised
[Xiaomi Home setup and reconnection on MJSTG1 FULL](../robot/docs/SOFTAP.md).
These observations cover the tested builds and accounts. They do not
establish compatibility across all products, regions or backend revisions.

Host fixtures cover record fragmentation, login, request correlation,
repeated IDs, timeouts, reporting and enrollment changes. Backend-specific
diagnostics such as `_otc.ncinfo` and `_otc.ncstat` are outside the implemented
report set. See [validation](VALIDATION.md) for the automated coverage.
