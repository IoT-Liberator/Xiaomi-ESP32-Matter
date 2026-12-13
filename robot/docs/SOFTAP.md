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

### Stock reference on the MJSTG1 bench

On December 13, 2026 the owner removed a robot running Xiaomi 2.0.8 and
manually selected its open hotspot during setup in Xiaomi Home. The filtered
UART recorded an AP client, `miIO.config_router`, AP departure, station
association, an IP address and Cloud readiness, in that order. The same
device returned online in the account. No `miIO.config_router_safe` or
`miIO.handshake` marker appeared. The log retained method names only.
It cannot establish which account fields were used or how the phone
established the setup session.

Before setup, the robot also advertised FE95 service data without a local
name. The 14-byte payload matched the [3H format](../../docs/XIAOMI_BLE.md)
with Xiaomi product number 190, version 3, mode 0, capability 0x1D and a
Wi-Fi suffix matching the hotspot. A matching advertisement was no longer
observed after enrollment. This confirms BLE discovery during setup.
The data does not establish a GATT connection or BLE provisioning.

### Phone trial on FULL

On December 13, 2026 the owner removed the MJSTG1 in Xiaomi Home while
FULL 0.1.10 was running. The board restarted with its network still saved.
A separate local factory reset removed the network and Matter fabrics.
The bench switched to FULL 0.1.11 over UART without booting stock. The
unconfigured board started its open hotspot automatically.

The phone joined and received a DHCP lease. The device saw a setup session,
a product information request, an accepted router configuration and an IPv4
commit. The owner confirmed the robot online in Xiaomi Home and the inventory
matched its original identity. After another restart the device rejoined
Wi-Fi without reopening its hotspot and answered `miIO.info` over both
Xiaomi Cloud and the authenticated LAN service. Amicro was disconnected
throughout. This verifies provisioning independently of physical cleaning
and docking commands.

### Matter alongside Xiaomi Home

On the same bench, the phone initially used a different Wi-Fi network.
Two direct attempts failed. A provisional fabric appeared and disappeared
without a completed commissioning event. An IP-only `chip-tool` controller
then commissioned the unit, read one fabric and software version 1011 over
CASE, and opened an enhanced commissioning window. The owner added the
accessory in Apple Home on the robot's local network. The controller read
three fabrics. Removing only its own fabric left two. Both persisted across
a restart and Xiaomi Cloud and authenticated LAN requests still succeeded.
This tested multi-admin commissioning.

### Direct Apple Home and BLE trials on FULL 0.1.11

In a subsequent trial the owner removed the accessory from Apple Home.
One fabric remained. Clearing only the dedicated Matter storage on the
bench preserved Wi-Fi, Xiaomi enrollment and the factory onboarding record.
The authenticated LAN service confirmed zero fabrics and Xiaomi Cloud
answered before pairing. Apple Home then commissioned the device directly
on the same local network. Two commissioning completions were observed and
LAN reported two fabrics. Xiaomi Cloud continued to answer. No chip-tool
fabric was present.

For the next trial the owner removed the robot from both apps. The same
FULL image performed a full factory reset. The owner used the factory QR
already displayed locally before the network was removed. The device started
BLE advertising without a saved network or fabric. Advertising stopped and
the setup hotspot closed without an AP client or Xiaomi router request.
The station associated, obtained IPv4 and completed commissioning in Apple
Home. The Xiaomi inventory no longer included the device.

The owner then opened pairing mode in Apple Home and invited a separate
chip-tool controller over IP. Before and after a normal restart, CASE reads
reported three fabrics, current fabric index 3, software version 1011 and
device type 0x0074 on endpoint 1. Amicro remained disconnected throughout.

### Removing the last Matter fabric

On FULL 0.1.11, removing the last fabric after Matter-only setup left the
bench unit connected to its router. The saved station kept Xiaomi setup
closed. On MJSTG1 starting with 0.1.12 the broker handles that transition.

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
distinguishes a locally generated replacement from a provisioned credential.
An unmarked legacy token stays usable. An upgrade cannot infer a removal that
already happened. If power fails after fabric removal but before the empty
journal is saved, the pending action is lost. For an already stranded board
use the ordinary factory reset to start setup again.

On the isolated ESP32 running FULL 0.1.12, Apple Home provisioned Wi-Fi
from an empty profile without Xiaomi setup. The console recorded two fabric
commits. After removal in Home the board still had one fabric for a time.
The last removal cleared Wi-Fi. An automatic restart returned to empty
settings, BLE advertising and the open setup hotspot 6.7 seconds after the
clear marker. The fabric count was then zero. The test did not identify
the administrator of the remaining fabric. No factory reset or Amicro
command was used during this trial.

### FULL session handling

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

The initial phone session is provider-specific. The default profile has no AP
listener. There is no fallback from `miIO.config_router_safe` to the UID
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
to Xiaomi Home. No Mac dialog or hotspot password is needed.

The broker requires an empty station profile, no Xiaomi account, BLE
registration or Matter fabric, and no competing transaction, pending
rollback or active Matter fail-safe. Opening the AP leaves the enrollment
journal untouched. Reconnecting does not extend the 30-minute window.
Loss of eligibility closes the idle AP.

The [provider](../main/rvc_softap_owner.cpp) checks the connected station
and its DHCP lease before establishing a temporary setup session. The
lease identifies a connection, not the owner of an account. Only product
information and the setup transaction are available in that session.
The firmware clears it on a disconnect or a successful submission. A failed
station transaction can reopen the AP within the original window. A successful
commit clears the window.

The radio simulation can prove association and DHCP. The encrypted host tests
can prove the setup transaction with synthetic data. Only the phone trial
can establish compatibility with Xiaomi Home.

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

A factory reset renews the local LAN enrollment when present. The offer does
not supply a replacement LAN credential. A compatible pairing implementation
must support the actual device enrollment lifecycle. An existing Cloud session
or a stale LAN login cannot validate a new enrollment.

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
