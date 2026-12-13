# MIIO LAN, Xiaomi Cloud and dual provisioning feasibility

Updated for 0.7.0 development. [MIIO LAN and local signed OTA](MIIO_LAN.md) and an
[experimental OTS client](XIAOMI_CLOUD.md) are implemented and locally tested; Xiaomi BLE
provisioning and the remaining Cloud functions listed in that document are incomplete. On real 3H units
(2026-12-11) this firmware was installed, its Cloud client came online and its MIIO LAN service answered.

## Decision

**MIIO LAN and an experimental OTS client are implemented. Complete Xiaomi Cloud and BLE
provisioning remain an integration project with explicit software and qualification gaps.** Both flash and
runtime RAM must be budgeted against an actual implementation.

A common control/state layer should own UART requests, readback, manual override and limits.
Matter and MIIO then become adapters to that layer. One component must own Wi-Fi provisioning,
reconnection and credential commits; one NimBLE host must own services and advertising. Cloud
identity, LAN authorization and Matter fabric identity must remain distinct.

## What existing credentials mean

The existing sanitized stock analysis identifies DID plus a factory PSK as the device's cloud
authentication material. Embedded root certificates verify the remote server; their presence
alone does not identify the device to Xiaomi. The LAN token serves another authorization path.
Do not equate a root certificate with a client certificate/private-key pair or assume the Matter
DAC can substitute for Xiaomi identity. See the workspace's
`Exports/firmware-analysis/stock-cloud-authentication.md` for the existing static evidence.

Reusing this owner's genuine per-device material may be necessary for compatibility, but does
not prove that a new client is accepted by the current backend, preserves account binding, or
implements the complete enrollment/reconnect protocol. These require separately scoped device
and backend qualification. No credentials belong in source, logs or public firmware artifacts.

The public [Xiaomi integration documentation](https://github.com/MiEcosystem/miio_open/blob/76b9644a3dc84c1702a3e6817ac54f5fe0c597e4/wifi-ble/README.md)
describes supplied MIIO modules and UART integration; it does not establish an available cloud
component that can simply be linked with this IDF/Matter pair. The [python-miio protocol
implementation/documentation](https://python-miio.readthedocs.io/en/latest/api/miio.protocol.html)
is useful evidence for LAN behavior, not a Xiaomi device-side cloud implementation.

## BLE coexistence on this ESP32

The pinned SDK's
[`ConfigureExtraServices`](https://github.com/espressif/connectedhomeip/blob/93abd8e6891bb578ea63254fb29d099936f345c8/src/platform/ESP32/nimble/BLEManagerImpl.cpp#L1454)
provides a structural route to additional GATT services alongside Matter. FE95 and FFF6 could
therefore share one host. Definitions must retain their referenced storage; this API does not
deep-copy every UUID/characteristic object. Check implementation ordering instead of relying on
the misleading `afterMatterSvc` parameter name in this pinned revision.

Shared GATT services do **not** establish simultaneous discoverability by both phone apps.
The SDK's [multiple-advertisement support](https://github.com/espressif/connectedhomeip/blob/93abd8e6891bb578ea63254fb29d099936f345c8/docs/platforms/esp32/ble_settings.md#L102)
requires BLE5. The classic ESP32 target lacks the required capability, as reflected by
[IDF's extended-advertising gate](https://github.com/espressif/esp-idf/blob/v5.5.5/components/bt/host/nimble/Kconfig.in#L592).
Legacy scan-response data is limited to 31 bytes. Xiaomi Home recognizing a combined advertisement
or scan response is a hypothesis, not observed compatibility.

The first implementable design should use explicitly selected, mutually exclusive commissioning
windows with a shared BLE/Wi-Fi owner. Simultaneous GATT access can be investigated afterward;
two independently initialized provisioning stacks are not the proposed architecture.

Version 0.4.0 already retains NimBLE to reopen physical Matter commissioning. This removes the
previous post-commissioning memory reclamation, documented in the
[ESP-Matter lifecycle](https://github.com/espressif/esp-matter/blob/1e0e4bcd501235a695fd3f9699aa1980824fb2b0/components/esp_matter/esp_matter_core.cpp#L168).
It does not add Xiaomi pairing/authentication or make its phone application recognize the device.

Wi-Fi ownership is essential: the pinned [Matter commissioning driver](https://github.com/espressif/connectedhomeip/blob/93abd8e6891bb578ea63254fb29d099936f345c8/src/platform/ESP32/NetworkCommissioningDriver.cpp#L115)
retains previous configuration and can restore it after an incomplete fail-safe transaction.
A second component directly changing Wi-Fi settings can conflict with this behavior.

## Space and measurement gates

The flash is 4 MiB with the manufacturer's partition table, whose application slots are
0x160000 bytes; a signed application must fit **1,441,780 bytes** (why 12 bytes less than the
slot: [SIZE_BUDGET.md](SIZE_BUDGET.md)). Read the current `build-matter/verification.json` for
the exact signed size and the space left, and [SIZE_BUDGET.md](SIZE_BUDGET.md) for the figures
of each image and what each feature costs. (Releases up to 0.7.0 were measured against a
project layout with 1,966,080-byte slots, which is no longer built.)

The 0.4.0 linker report is exported in `build-matter/static-memory.json`, with contributions in
`archive-memory.json`. DRAM/IRAM remaining there is **linker-region capacity**, not the runtime
heap, a largest-allocation guarantee, or proof of sufficient memory after commissioning.
The current TLS configuration has 16 KiB RX and 4 KiB TX buffers; TLS sessions, BLE, CASE,
subscriptions and OTA introduce dynamic allocations. Runtime heap minimum, largest free block
and stack watermarks are still unmeasured.

Before committing to all three extensions:

1. Build a bounded MIIO LAN adapter using the shared UART/control layer; measure incremental
   binary/static RAM sizes and authenticated discovery/read/write behavior on the owner's device.
2. Implement one Wi-Fi transaction owner and selected provisioning windows; verify Xiaomi phone
   discovery/authentication plus Matter fail-safe rollback without credential races.
3. Establish the exact cloud protocol/component and per-device identity requirements, then measure
   cloud reconnect and peak TLS memory alongside BLE, CASE, subscriptions and OTA.
4. Retain two signed OTA slots and a working recovery path; measure before sacrificing diagnostics
   or proposing a hardware change. A larger flash alone would not solve insufficient SRAM.

Until these measurements exist, the defensible answer is: LAN likely worth prototyping;
Cloud plus both provisioning experiences remains conditional. The current linear speed/noise/
power model is unrelated to this memory/protocol feasibility question.

## Cloud/BLE specification handoff

The decompilation task's consolidated static specification is in the workspace's
`Exports/coexistence-review/cloud-ble-implementation-spec.md`. It supersedes the earlier
`cloud-contract.md` where they differ. The public root certificate is
`Exports/coexistence-review/mijia-root-stock.pem`; its DER SHA-256 is
`0EFA59BD969170149136A494C735D2FABAD3BDDF28345C0D3435E9B337BE8BBE`.
These artifacts contain public protocol evidence, not
per-device credentials. The public root is embedded in 0.6.0; no per-device secret is embedded in source.

Recovered details now support offline implementation of the bounded OTS stream codec,
lossless DID64 login JSON, signing interface, clock-sync codec and core reporting builders.
The login verification keys are `did` and `sign`; DID is an exact unsigned JSON integer,
so a double-based JSON conversion is unsuitable. The normal initial-path signing transcript
is reconstructed as 32 zero bytes followed by a 32-byte, zero-padded ASCII challenge field,
not the challenge alone or a hex-decoded challenge. Buffer layout is static evidence;
present-backend acceptance remains untested. The public Mijia Root and stock TLS name
`Mijia Cloud` are recovered; no live handshake has verified current server policy.

BLE evidence establishes the FE95 server database and a typed binary provisioning data
model containing WLAN, account and regional fields. A complete normal mb3 server
registration/login transcript, verified application opcodes and fragmentation, response
status meanings, and binding persistence are still missing. Public GATT definitions alone
do not establish a functioning Xiaomi Home enrollment implementation.

Version 0.6.0 implements the private eFuse identity provider, OTS login/control and MIOT
property reporting. Remaining work includes the complete authenticated BLE session, full
Cloud diagnostics/events/account lifecycle. Version 0.7.0 implements the
[shared durable Wi-Fi adapter](WIFI_BROKER.md) and coordinated LAN/Cloud enrollment publication. The SDK review in
`Exports/coexistence-review/ble-normal-session-v2.md` identifies ownership checks required
for both Matter and Xiaomi, including unrelated Matter commit/revert events, stale connect
timeouts, and changed passwords on the same SSID. Association must be distinguished from
usable IP. Backend acceptance, phone interoperability, persistence recovery and heap/radio
qualification still require controlled device tests.

The user selected radio **RO** and Xiaomi region **de** (Europe/Germany), which is the default
of the regions one image serves ([XIAOMI_CLOUD.md](XIAOMI_CLOUD.md), "Regions"). Persisted routing
metadata is present. OTS is opt-in through the per-device enrollment record;
remote OTU and Xiaomi BLE provisioning remain unavailable.
