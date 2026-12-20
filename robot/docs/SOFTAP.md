# MJSTG1 SoftAP provisioning

The 3H and MJSTG1 share the [Wi-Fi setup policy](../../main/xiaomi_wifi_setup.h),
[network transaction](../../main/wifi_broker_platform.cpp), [miIO wire codec](../../main/miio_wire.c)
and Xiaomi Cloud client. The 3H receives setup fields through an
[authorized FE95 session](../../docs/XIAOMI_BLE.md#wi-fi-provisioning).
MJSTG1 receives an offer through a separate AP transport. The code here
builds without the Xiaomi SDK.

## What is implemented

The [AP session](../main/rvc_softap_miio.h) implements the UID form of
`miIO.config_router` after the setup session is established. See the
[Wi-Fi setup guide, section 2](https://device.report/m/34af223e3151a07301a3c017359d8190370a48a29b481b3c82e80cfc7f68b2c5.pdf#page=2)
and the [public client](https://github.com/rytilahti/python-miio/blob/master/miio/device.py#L206-L212).

## Choosing a setup path

* **Xiaomi Home** uses the [FULL setup hotspot](#xiaomi-home-setup). The
  phone hands the robot its station configuration. An IPv4 lease on the
  hotspot only confirms the phone is connected. Check that the device comes
  online in Xiaomi Home and reconnects after restart.
* **Matter only** can provision an empty station through Matter BLE. Keep
  the robot's factory onboarding code available before clearing the network.
  This flow needs no Xiaomi account. A [Matter administrator](../../docs/MIIO_LAN_TOKEN_MATTER.md)
  can also configure local miIO access on an existing fabric.
* **Both services** can use one saved station. Commission on the same
  local network. To add another Matter controller, open a commissioning
  window from an existing administrator.

The MJSTG1 Xiaomi setup transport is SoftAP. The BLE advertisements
covered by the [FULL startup test](../../sim/rvc/README.md#full-startup-with-ble-and-xiaomi-home-softap)
are for Matter commissioning. Xiaomi Home enrollment and Matter commissioning
were exercised on earlier FULL firmware. The synthetic startup tests cover
radio and broker behavior independently of the phone applications.

## Removing the last Matter fabric

| Event | Station after the event |
|---|---|
| Boot with zero fabrics or rollback of an uncommitted first fabric | Unchanged |
| Another committed fabric remains or a new one commits before cleanup | Unchanged |
| Xiaomi account, BLE registration or independent LAN access remains | Unchanged, including while offline |
| Last committed fabric removed with no independent access | Both station snapshots cleared, then ESP32 restart |

The broker tracks commits and the settled fabric table at startup. It defers
cleanup during a transaction, fail-safe cleanup or an OTA trial that could
roll back. Once the journal is saved, the radio can finish the Matter reply.
Periodic MCU reads stop while outstanding work drains. The lifecycle worker
restarts the ESP32, allowing Matter BLE and the configured Xiaomi setup
provider to start again. The device keeps its Matter setup code, region and
Xiaomi records. The MCU receives no update or reset request.

The [LAN token marker](../../docs/STORAGE_MAP.md#mjstg1-lan-token-after-reset)
distinguishes a new device-generated token from one already in use.
It applies after a reset and when the Matter administrator requests LAN
access on a device with no saved token. Even a power loss between saving
the token and sending the reply leaves a way back into setup.
An unmarked legacy token stays usable. An upgrade cannot infer a removal that
already happened. If power fails after fabric removal but before the empty
journal is saved, the pending action is lost. For an already stranded board
use the ordinary factory reset to start setup again.

Removing the robot from Xiaomi Home is a separate operation. A local
factory reset also clears saved Wi-Fi and Matter fabrics. A locally generated token
counts as independent access once the device
has answered an authenticated LAN client.

## FULL session handling

* The provider calls `Session::Begin` with the device ID, a fresh setup
  session key and the retained Cloud region. It limits setup to the AP client
  and must call `End` on disconnect. An ordinary LAN discovery response
  contains no enrollment secret. Never use the LAN token as the setup key.
* `Exchange` checks the miIO envelope, device ID, integrity, timestamp and
  request shape. It accepts a numeric UID, SSID, password and optional
  `country_domain` and `gmt_offset`. The Cloud region selects the radio
  country. An omitted region retains the saved choice. Only regions in
  [the deployment table](../../main/deployment_region.h) are supported.
* Success consumes the session. The encrypted acknowledgement refers to
  the request ID. The broker still has to connect and acquire an address.
  Only BLE supplies a Bluetooth registration.
* The authenticated 3H and FULL RPC dispatchers acknowledge `miIO.bind_stat`
  and `user.bind_key` without storing their parameters. Both dispatchers
  reject router setup on the regular LAN and Cloud paths.

The initial phone session is provider-specific. The default developer build
has no AP listener. There is no fallback from `miIO.config_router_safe` to the UID
request or support for a bind-key-only request.

## Xiaomi Home setup

Enable `RVC_SOFTAP_OWNER=ON` with `RVC_XIAOMI_CLOUD=ON` and the AP and
DHCP options from [sdkconfig.softap-owner](../sdkconfig.softap-owner).
The [FULL example](../../sim/rvc/README.md#full-startup-with-ble-and-xiaomi-home-softap)
shows the order of the configuration fragments. Leave external adapters, `RVC_BENCH_J1` and
`RVC_SOFTAP_LAB` off. After a factory reset this build starts an open
hotspot automatically, matching the stock Wi-Fi setting. The device uses
its own factory identity for the hotspot name. Choose the robot manually
on the phone in Wi-Fi settings when Xiaomi Home requests it, then return
to Xiaomi Home.

The broker requires an empty station profile, no Xiaomi account, BLE
registration or Matter fabric, and no competing transaction, pending
rollback or active Matter fail-safe. Opening the AP leaves the enrollment
journal untouched. Reconnecting does not extend the 30-minute window.
Loss of eligibility closes the idle AP.

The [provider](../main/rvc_softap_owner.cpp) checks the connected station
and its DHCP lease before establishing a temporary setup session. The
lease identifies a connection. Only product
information and the setup transaction are available in that session.
The firmware clears it on a disconnect or a successful submission. A failed
station transaction can reopen the AP within the original window. A successful
commit clears the window.

## Selecting an implementation

Use the [UDP provider interface](../main/rvc_softap_udp.h) for a protocol
that exchanges unicast datagrams after DHCP. Set `RVC_SOFTAP_UDP_PROVIDER`
to its C++ source file and enable `CONFIG_ESP_WIFI_SOFTAP_SUPPORT=y` and
`CONFIG_LWIP_DHCPS=y` in the robot build. Keep `RVC_BENCH_J1` and
`RVC_SOFTAP_LAB` off. A provider that needs to own the socket or use
another transport can instead implement [the full adapter](../main/rvc_softap_radio.h)
and [offer lifecycle](../main/rvc_softap.h) via `RVC_SOFTAP_ADAPTER`.

An external provider can start its AP during recovery of an empty profile without
an account, a BLE registration or a Matter fabric. Setup is deferred while
the boot policy allows automatic rollback. This decision is made at radio
startup. If a trial ends while the station remains idle, a later radio start
is needed for that decision to run again.

## Transport lifecycle

1. The provider supplies the AP configuration and listening port. The radio
   admits one station. The [transport](../main/rvc_softap_udp.cpp) opens the
   socket after association and DHCP, bound to the AP interface and its IPv4
   address. It uses no wildcard or LAN fallback.
2. On each broker tick the transport can receive one datagram without blocking.
   Packets larger than `MIIO_PACKET_MAX` are discarded. The provider owns peer
   selection, the phone protocol and duplicate handling. Packet memory
   and the temporary offer are cleared after processing. Do not retain pointers
   to either buffer or log any packet or provisioning data.
3. `Ignore` drops the packet. `Reply` permits a response without staging a
   configuration. Only `Authorized` can return a complete offer for the
   [network broker](../../main/wifi_broker_platform.cpp). A transport response
   proves neither successful station association nor Cloud ownership.
4. The broker checks the profile, region and transaction state. `Staged`
   precedes radio shutdown. A disconnect discards the peer, socket and queued
   datagrams. The provider must clear its remaining peer state in `Left`.
   `Committed` or `RolledBack` can arrive after the AP has closed. No phone
   reply is possible over that closed socket.

The offer does not supply a replacement LAN credential. Verify enrollment
with a fresh session after the station commits.

## Verification

Run `bash robot/tests/run-softap.sh` from the repository root. The host tests
exercise real loopback UDP sockets, synthetic Wi-Fi events, a test-only
provider and independent encrypted request and response vectors. A separate
test links the owner provider and checks admission, DHCP, session lifetime,
product information, rollback and commit using simulated SDK calls.
`tools/run-wifi-broker-tests.sh --sanitize` compares the BLE and AP commits.
The separate `RVC_SOFTAP_LAB` option supplies an in-memory offer
for the existing esp-emu radio tests. Neither fixture speaks Xiaomi Home.

A physical result needs the FULL application to remain active across reset,
the phone to complete setup, the same device to appear online in the owner's
account and the new enrollment to survive restart. Keep the companion MCU
disconnected for this bench test.
