# MJSTG1 MIoT RPC

The signed MJSTG1 FULL release serves authenticated miIO LAN requests with
MIoT control, numeric diagnostics and ESP32 updates. The default developer
build enables a read-only MIoT interface. The temporary J1 build omits these
services. See [coverage by interface](RVC_MAPPING.md#coverage-by-interface)
to compare MIoT with the standard Matter controls.

Matter commissioning alone does not enroll a Xiaomi account or create an
independent LAN login. On broker builds an authorized Matter administrator
can use the [local access extension](../../docs/MIIO_LAN_TOKEN_MATTER.md).
It preserves an existing device token, including when Cloud is configured.

## Build options

| CMake option | Effect on a broker build |
| --- | --- |
| All options below off | `miIO.info`, `get_properties` and LAN-only `matter.get_onboarding` |
| `RVC_MIOT_CONTROL=ON` | Adds `set_properties` and `action` on enabled transports |
| `RVC_UART_DIAGNOSTICS=ON` | Adds LAN-only [numeric UART counters](BENCH_DIAGNOSTICS.md) |
| `RVC_XIAOMI_CLOUD=ON` | Links the shared Xiaomi transport for an already enrolled device |

The [OTA build](RVC_OTA.md) adds `miIO.get_ota_state`,
`miIO.get_ota_progress`, `miIO.ota` and the separate one-boot
`miIO.xdumper` operation on LAN. It accepts signed ESP32 applications only.
An authenticated owner update may replace an inactive OEM
slot. The `replace_stock` field is optional. `restore_stock` selects the signed
[OEM restore package](RVC_OTA.md#replacing-or-restoring-the-oem-application).
Neither transport provides an MCU update,
a generic reboot command or a factory reset method.

## What the MCU supplies

`get_properties` takes an array of 1–15 addresses. Each item has `siid`,
`piid` and an optional `did` correlation label. Responses retain request
order. `set_properties` adds a typed `value` to each item. A batch can
contain both successful and rejected items. Inspect each `code` separately.

| Address | Readable value | Writable with control enabled |
| --- | --- | --- |
| 1.p1, 1.p2, 1.p4 | Local manufacturer, model, ESP firmware version | No |
| 2.p1, 2.p2 | Run status, fault | No |
| 2.p4, 2.p5, 2.p6 | Cleaning mode, water level, suction | 1–3, 1–3, 0–3 |
| 3.p1, 3.p2 | Battery percentage, charging state | No |
| 4.p1, 4.p2 | Alarm, volume | Boolean, 0–100 |
| 8.p1 | Write-only direction | 0–4 |
| 9.p1–p5 | Current and cumulative cleaning counters, in MCU units | No |
| 11.p1–p2, 14.p1–p2, 15.p1–p2 | Filter and brush percentages and counters | No |
| 12.p1, 12.p2 | Language, do not disturb | 0–8, Boolean |
| 16.p1 | Mop presence as 0 or 1 | No |

The local serial field 1.p3 returns unavailable because the module has no
verified robot serial. `miIO.info` returns the product model, software and
hardware revisions, uptime and link statistics. A build with OTA also
reports its boot health.

The `action` method takes `siid`, `aiid` and an optional empty `in` array.
The [profile](../main/rvc_spec.c) admits 2.a1 and 2.a2 for start/resume
and pause/stop, 6.a1 for Identify, and 13.a1 and 13.a2 for return to dock
and cancellation. It also recognizes 11.a1, 14.a1 and 15.a1 for consumable
resets. Direction and consumable resets have no physical validation here.
The dock command is 13.a1. The dispatcher rejects 2.a3.

These are raw MIoT operations. A mode write alone never starts cleaning.
See [Matter RVC mapping](RVC_MAPPING.md) for the separate Matter command
planner. Both use the same UART engine.

## Freshness and failure handling

The dispatcher reads the shared cache of 23 validated MCU scalars. At
180 seconds a value expires. A miss or expired value goes through the
UART queue in groups of up to eight properties. After a scheduled request
expires with neither a poll nor a readback from the MCU, a cache miss
returns unavailable immediately. Periodic polling continues. The first
`get_down` restores live reads, even before the MCU returns the first value.
A previously responsive MCU with stale values still gets a fresh request.

| Code | Interpretation |
| --- | --- |
| 0 | Value available or operation acknowledged |
| −4003 | Unsupported address or a refusal from the MCU |
| −4004 | Unavailable read or unconfirmed operation |
| −4005 | Value outside the profile |
| −32000 | Request busy or unavailable |
| −32601 | Method unavailable on this build or transport |
| −32602 | Invalid parameters, including duplicate property addresses |

The dispatcher uses the existing four-second UART budget per operation.
A pending Matter request retains its ticket. A queued RPC that times out is
withdrawn. An in-flight command can have an unknown outcome. The dispatcher
does not repeat it.

After a SET timeout the UART engine requests a fresh read of the readable
subset only. It never requests direction (8.p1). Entries already expired
on this tick release their queue slots first. If all slots still contain
live requests, the extra read is best effort. Periodic settings polls
include suction, cleaning mode and water level. A timeout in the MCU
part of a batch preserves local, cached and unsupported item results.

## Optional cloud transport

Service activation requires an enabled enrollment, an existing account,
a usable device identity, a ready network and [SNTP synchronization](../../docs/TIME_SYNC.md).
Commissioning and an active update take priority over a Cloud connection. Enabling cloud alone leaves
RPC control disabled. The cloud reporter coalesces fresh scalar values,
commits the transmitted snapshot on acknowledgement and accepts the
argument-free redraw event 7.e2 while online. Map points, cleaning records
and log strings stay local. The Cloud dispatcher excludes onboarding
information, UART statistics and signed updates. These miIO operations
are available over authenticated LAN.

### Removing the device from Xiaomi Home

With `RVC_XIAOMI_CLOUD=ON`, the authenticated Cloud worker can deliver
`miIO.restore` when the owner removes the device from Xiaomi Home. The RVC
uses the [3H unbind operation](../../docs/XIAOMI_CLOUD.md#unbinding). It
reserves an ESP32 restart four seconds later and asks the broker to forget
the Xiaomi account, Cloud switch, BLE registration and UTC offset. The
session can return `["ok"]` after the broker accepts the change. The Wi-Fi
network, region, LAN enrollment and Matter fabrics stay in place. The
request sends no commands to Amicro and does not start a new pairing window.

The LAN reply is −30020. Without the Cloud option the method is absent
(−32601). An active update or trial lock, a busy UART or another lifecycle
operation returns −30012 before the broker is called. If the broker refuses
the change, the response is also −30012 and the reserved restart still runs.
A factory reset is a separate operation.

## Reproduce with synthetic data

Run from the repository root. The host test requires C11 and C++17
compilers, pkg-config and libcjson. It builds read-only, control, cloud and
combined profiles, using a simulated UART peer, a fake updater and an
in-memory cloud session. The unlink case exercises duplicate Cloud delivery,
the broker call, delayed ESP32 restart and LAN and update refusals. It uses
a stand-in for the broker. The broker tests separately verify that forgetting
the account preserves Wi-Fi and the LAN enrollment.

```sh
bash tools/run-rvc-miot-tests.sh --sanitize
```

With the [esp-emu environment](../../sim/e2e/README.md) active, pass an
existing build directory and flags matching that binary. For example, use
the first command for a diagnostic read-only build, the second for a
diagnostic build with control and OTA enabled.

```sh
python3 -B -m sim.rvc.miot_rpc --build robot/build-diag --stats --late-mcu
python3 -B -m sim.rvc.miot_rpc --build robot/build-full --stats --control --ota
```

Each invocation creates a fresh virtual profile and uses loopback with a
synthetic Amicro. The first starts without the MCU and then attaches it.
The second tests refusal, seven settings, Identify, start, pause, resume,
return to dock and readback. The `--ota` flag only reads state and progress.
Neither test creates an account, exercises external TLS or validates
Xiaomi Home or a physical MCU.
