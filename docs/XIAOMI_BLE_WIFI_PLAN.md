# Xiaomi BLE and shared Wi-Fi: implementation prerequisites

**Implementation update, 0.7.0:** [the active broker](WIFI_BROKER.md) implements steps 1–3
below, including endpoint-0 ownership, checked joint fabric/WLAN recovery and shared LAN/Cloud
enrollment publication. BLE/GAP coordination, actual mb3 authentication and application binding
remain pending. The investigation sections below preserve the historical 0.6.0 source baseline;
statements about unchanged runtime or absent patches apply only to that investigation.

**Implementation update, 2026-12-01:** the advertising/GAP coordinator and the
authentication-provider interface of step 4 exist behind `CONFIG_XIAOMI_BLE`, off by default:
[XIAOMI_BLE.md](XIAOMI_BLE.md). The coordinator is a linker redirection in front of NimBLE, not
a patch of the SDK, so the rows on GATT routing and on advertising ownership in "SDK integration
that a thin wrapper misses" are answered there. The provider of the firmware refuses every
exchange; step 5 and issues #16 and #17 are as open as before.

## Newly resolved BLE behavior

- The stock server distinguishes registration completion (also persists registration material)
  from saved-key login. Authorization requires the actual verified completion path, authorized
  state and the same live connection/generation. A generic callback returning zero is insufficient.
- BLE workflow status **2** indicates the IP-ready/local-connected stage (also used after Cloud
  loss); **3** means Cloud transport online; **6** is internal cleanup and is not sent as success.
  None independently proves account binding.
- `miIO.bind_stat` is an incoming acknowledgement/volatile bind-key cleanup handler, not a
  getter returning binding state. Its `result:["ok"]` is not a durable account-bound flag.
- Account UID in the provisioning candidate is **LE64**. This differs from factory DID byte
  interpretation and from the numeric/string JSON representations used by OTS and property reports.
- Stock persists UID, region and WLAN before connection. Its reset path deletes Xiaomi
  registration and requests restore/reboot. Candidate cancel, WLAN rollback, Xiaomi reset,
  backend unlink and full Matter reset must therefore be distinct replacement operations.
- The factory PSK, 16-byte LAN token, 12-byte BLE registration material and transient bind key
  have different roles. A mutable LAN-token update primitive exists, but normal provisioning
  has not been shown to invoke it. Preserve LAN-token continuity unless its rotation transition
  is explicitly established; do not derive rotation from BLE authentication success.

The public [Wi-Fi/BLE guide](https://github.com/MiEcosystem/miio_open/blob/76b9644a3dc84c1702a3e6817ac54f5fe0c597e4/wifi-ble/README.md)
matches the communications-module/UART architecture. The inspected
[`mijia_ble` branch](https://github.com/MiEcosystem/mijia_ble/blob/d25461b77c24968977c7d7f322ffd21b92f7b7f4/README.md)
targets Nordic and requests a separate standard-auth library; its repository description alone
does not establish an available mb3/Xtensa provider. Actual profile selection, safe authentication,
application framing and phone/backend binding semantics remain prerequisites.

## Shared owner and storage design

Use one application-owned Network Commissioning driver on endpoint 0, the existing CHIP
connectivity manager/IDF station, and one serialized transaction coordinator on CHIP. It owns
candidate validation, disconnection, association/IP verification, persistence and rollback.
Matter and Xiaomi credential mutations must both acquire its lease. Other services consume the
committed WLAN/enrollment generation.

A versioned journal records previous/candidate state and owner before applying changes, and a
checked durable decision before removing rollback evidence. Recovery restores pending work or
materializes committed work. A failed/ambiguous write or restore retains evidence and blocks new
writers; it never erases the entire NVS partition. Storage is the `wifi_broker` namespace
of the device record range ([STORAGE_MAP.md](STORAGE_MAP.md)). Immutable identity stays in the
enrollment record and eFuse. No partition change is proposed.

A separate mutable enrollment record is required: current LAN and OTS code load UID/token once
from the enrollment record. Future committed enrollment changes must refresh both consumers
consistently, invalidate old sessions/replay state, and preserve identity/token separation.
Radio RO and region de remain separate fields.

## SDK integration that a thin wrapper misses

| Verified issue | Implementation consequence |
| --- | --- |
| The vendor driver can skip applying a new password for the same SSID, loses some storage/error results and leaves a connect timeout alive across rollback. | Own the credential/timer contract; do not blindly forward Add/Connect/Commit/Revert. Prove callback routing and legacy backup migration. |
| General Commissioning commits fabric data and disarms fail-safe before a later network commit event, whose return value is ignored. | Add a checked finalization path before success. Cross-store power-loss recovery must be resolved, including network-only commissioning and UpdateNOC. |
| The new data-model registry handles commands before legacy callbacks. | An old-style user command callback is not a demonstrated interception point. Integrate with the actual new-style cluster or an explicitly tracked SDK hook. |
| Extra GATT registration does not route all CCCD/notification/disconnect events for Xiaomi; listeners cannot veto the SDK's primary callback. | Provide explicit profile/attribute routing and session revocation on the single NimBLE host. |
| Advertising stop is asynchronous; an already-idle advertiser emits no new stop transition. Matter can reopen its advertiser through several paths. | Selected commissioning windows need shared admission, stop/idle acknowledgement and restoration. An AppDelegate notification after opening is not an admission veto. |

A vendor patch, if chosen, must be reproducible against pinned sources and have post-patch source
hashes in build verification. Checking only the SDK HEAD commit does not detect local source edits.
No SDK patch has been made in this investigation.

## What can be implemented next

1. Versioned WLAN/enrollment journal and ownership core, with native fake-storage/error fixtures.
2. Endpoint-0 driver, legacy backup recovery, generation-safe connect/scan/status routing.
3. Checked Matter finalization and a tested cross-store recovery decision.
4. BLE advertising/GAP coordinator and authentication-provider interface.
5. A reviewed actual mb3 provider plus verified application framing/result contract.

A successful provider callback must never be substituted for missing authentication. The first
four steps can progress independently with explicitly synthetic authorized-session fixtures.
Actual registration/login, re-enrollment, phone discovery, Cloud binding, NVS capacity and peak
memory/radio behavior remain later normal-device qualification.

## Evidence

Workspace artifacts:

- `Exports/coexistence-review/ble-normal-provisioning-investigation.md` and its evidence JSON:
  server phases, status producers, storage/reset ownership and `miIO.bind_stat` follow-up.
- `Exports/coexistence-review/wifi-broker-integration-investigation.md` and its source manifest:
  exact SDK callbacks, finalization gap, journal policy, advertising ownership and validation gates.
- `Exports/coexistence-review/wifi-broker-model/journal_model.py`: **10 passing model tests**,
  including **36 power-cut prefix cases**. This assumes atomic old/new blob replacement; it is
  not an ESP-IDF/NVS execution test or proof of Matter fabric/WLAN atomicity.

The 0.6.0 runtime and all 61 source/build manifest entries remain unchanged. No device, credential,
backend, BLE radio, firmware flash or eFuse operation was performed during this investigation.
