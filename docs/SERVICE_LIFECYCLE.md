# When Matter, Bluetooth LE, miIO and Cloud run

The [service planner](../main/service_plan.c) keeps Matter and the MCU link
active in every profile. An appliance can join Matter with no Xiaomi account
and use [miIO LAN](MIIO_LAN.md) without Xiaomi Cloud. The profile describes
saved configuration. A temporary loss of connectivity changes which services
can run while preserving that configuration.

## Profiles

| Profile | Saved Wi-Fi | Matter fabric | Xiaomi account ready |
| --- | --- | --- | --- |
| `configuration` | No | Either | Either |
| `network` | Yes | No | No |
| `matter` | Yes | Yes | No |
| `xiaomi` | Yes | No | Yes |
| `matter+xiaomi` | Yes | Yes | Yes |

An account counts as ready when enrollment contains a UID, Cloud is enabled
and the device identity and primary token are usable. LAN access can also
exist independently of an account.
For example, the [administrator command](MIIO_LAN_TOKEN_MATTER.md) can enable
local miIO on a Matter-only appliance while it stays in the `matter` profile.

## Network services

| Service | When it can run |
| --- | --- |
| Matter | Always initialized. Network reachability and a commissioned fabric are required for normal control. |
| miIO LAN | Configured Wi-Fi, IPv4 address, committed token, no armed commissioning fail-safe and no initial wait for time. |
| Xiaomi Cloud | Configured Wi-Fi, IPv4 address, ready account, committed token, valid clock and no armed commissioning fail-safe. MJSTG1 also defers Cloud while commissioning or updating. |
| SNTP | A usable network and a consumer waiting for a valid clock, during the windows below. |

The [manager](../main/service_manager.c) stops unneeded services before
starting others. A failed start can be retried after five seconds. The
application polls LAN and Cloud while they are active. An armed commissioning
fail-safe makes both release memory for commissioning. Successful completion
or fail-safe expiry lets the planner start them again when eligible.

## Time

[SNTP](TIME_SYNC.md) runs on demand. A Cloud account with a LAN token needs
a valid clock to check certificates. Active purifier schedules also need
time when a time zone is known and the unit has a fabric or a Xiaomi account.

The initial window lasts up to **30 seconds** after address acquisition.
A valid clock ends the wait early. While time is still missing, a new
30-second window opens every 300 seconds from address acquisition. LAN can
start after the initial wait and stays available during retries. Purifiers
can use Matter time. [MJSTG1](../products/mijia.vacuum.v2/lan_service.cpp)
requires an SNTP sync in the current boot for Cloud. Matter OTA runs
independently of clock validity.

## Bluetooth LE lifetime

| Boot state | BLE policy |
| --- | --- |
| No saved network | Keep the host available for setup for this boot. |
| Saved network, no fabric | Make BLE available for commissioning windows. |
| Saved network and a fabric | Boot without BLE and release its memory. Use the existing IP connection for Matter. |

In the window-based mode the host can shut down once a fabric exists, the
window has closed, the fail-safe is disarmed and no BLE link remains.
Advertising must stop and the state must stay quiet for five seconds.
New activity cancels the countdown. Releasing controller memory lasts until
reboot. Hosting BLE and advertising a particular service are distinct.
The [purifier coordinator](XIAOMI_BLE.md) schedules Matter and FE95 advertisements
according to their individual setup states.

## Measuring TLS

In a diagnostic build with `CONFIG_SERVICE_PLAN_LOG=y`, [service reports](../main/service_report.c)
show memory pressure during Cloud connection and commissioning.

| Log prefix | Interpretation |
| --- | --- |
| `service_tls` | Samples around each asynchronous TLS connection step. Outcome 1 means connected, −1 failed and −2 abandoned. |
| `service_heap` | A new low in the largest free block, sampled every 10 ms and reported in steps of at least 512 bytes. |
| `service_commissioning` | Minimum free heap and minimum largest block since the preceding report, recorded at secure-session establishment, commissioning completion and fail-safe expiry. |

Short allocation peaks can occur between samples. Compare sampled values
with the minimum free heap since startup. On a diagnostic board,
`CONFIG_HEAP_USE_HOOKS=y` also records allocations of at least 256 bytes.
Use `tools/heap-holders.py LOG ELF` with the matching ELF to identify callers
at the lowest observed largest block. Keep logs private. An emulator with an
external controller omits the physical BLE controller's heap allocations.
