# Service lifecycle

The ESP32 starts its services from one place, and only those the unit needs. This page describes
the parts and the steps towards that; each step ships on its own.

| Part | Source | Tested by |
|---|---|---|
| What the unit knows about itself | `main/device_state.c`, its firmware port `main/device_state_port.cpp` | `tests/device_state_test.c` |
| What it needs to run | `main/service_plan.c` (pure) | `tests/service_plan_test.c`, a table and every combination of inputs |
| The plan in a log | `main/service_report.c` | a diagnostic build in esp-emu |

## The state

`device_facts_t` holds what survives a restart, each read from the source the firmware already
keeps:

| Fact | Source |
|---|---|
| a network is configured | the Wi-Fi broker's committed state (`wifi_broker_network_configured`) |
| a Xiaomi account | the enrollment: a user id and the Cloud switched on |
| a LAN token | the enrollment |
| a fabric | Matter's fabric table, as last refreshed (`matter_lifecycle_commissioned`) |
| on trial | the boot health record (`boot_health_pending`) |

`device_events_t` holds what this start has seen: an IPv4 address, a valid wall clock (from
whatever source sets it today; SNTP is unchanged), an open Matter commissioning window. A source
that cannot answer counts as "no"; an enrollment that is not published yet means no account and
no token.

## The plan

The profile comes from the facts alone:

| Profile | Network | Fabric | Xiaomi account |
|---|---|---|---|
| configuration | no | any | any |
| network | yes | no | no |
| xiaomi | yes | no | yes |
| matter | yes | yes | no |
| matter+xiaomi | yes | yes | yes |

The services:

| Service | Runs |
|---|---|
| MCU link, Matter | always |
| Bluetooth LE | in the configuration profile only. A unit with a network never starts it and gives its memory to the heap, so Matter commissions it on the network (DNS-SD). Back to configuration is a restart |
| MIIO LAN | a network, an address and a LAN token |
| Cloud | the LAN service's conditions, a Xiaomi account and a valid time |
| SNTP | only when a consumer needs a time that no other source gave; see "Time" |

Optional services are welcome when the memory allows them and are never required.

## Time

The service plan gives SNTP the first `SERVICE_SNTP_FIRST_S` (30 s) after
the station obtains its address, alongside Matter. This keeps the initial
memory peaks separate. On the Dormitor bench the largest free block fell to
1,088 bytes when SNTP and the other services started together.

[Time synchronization](TIME_SYNC.md) accepts DHCP servers before the
station gets its address. The client prioritizes servers from DHCPv4
option 42 and fills the remaining slots with fallback names immediately.
Only an IPv6-only link with DHCPv6 NTP support can wait for discovery.

The first window ends at synchronization or at its deadline. The LAN
service can then start if eligible. MJSTG1 requires a successful SNTP sync
in this boot before starting Xiaomi Cloud. The purifier can also use a
valid Matter clock. The following consumers request time.

| Consumer | Condition |
|---|---|
| the Cloud | `xiaomi_account` and a token; `xiaomi_account` is the Cloud's own start precondition (`xiaomi_cloud_identity_ready()`), so a unit whose Cloud cannot start runs no SNTP for it |
| a schedule or curve rule | a rule is active and its time zone is known, on a unit with a fabric or an account |

**While a commissioning fail-safe is armed**, and only then (`ble_policy_fail_safe()`, owner's
decision of 2026-12-09), the plan requires neither the LAN service nor the Cloud: their memory
goes to the commissioning. Both start again as soon as the fail-safe is disarmed, by success or
by expiry; nothing else is stopped (Bluetooth LE keeps its own rule). On the Dormitor bench (2026-12-09) the CASE Sigma2 after AddNOC
found no packet buffer with the LAN service running (largest free block 1,472 bytes), and the
fail-safe expired.

A consumer still without time after the first window tries again in a window of the same length
every `SERVICE_SNTP_RETRY_S` (300 s) of address; the LAN service, already running, is not
stopped for it. SNTP never runs on a unit with a network and no consumer, nor without an address
(`SERVICE_SNTP` in the plan, `tests/service_plan_test.c`; the component's own behaviour in
`components/time_sntp/test/test_time_sntp.c`). A clock once set stays valid when the link goes.

The Matter OTA requestor needs no valid clock (owner's decision of 2026-12-09, [OTA.md](OTA.md)):
it is not a consumer of SNTP.

## Steps

1. **Computed and logged, nothing acts on it.** The plan is computed on every turn of the main
   loop. A diagnostic build (`CONFIG_SERVICE_PLAN_LOG=y`, through `SDKCONFIG_EXTRA`) prints one
   line per change on UART0 with the free heap, the largest free block and the minimum since the
   start; a release image prints nothing (it keeps error-level logs only).
2. **Bluetooth LE without a network, and for Matter's windows without a fabric.**
   `main/ble_policy.cpp`, decisions in `service_ble_boot()` / `service_ble_stop()`
   (`main/service_plan.c`, host-tested in `ble_window()` of `tests/service_plan_test.c`). The Wi-Fi
   broker's boot runs inside the CHIP stack's start after the BLE manager's and before the CHIP
   task. It decides from the recovered network and the stored fabric table (`g/fidx`, and an
   operational certificate for one of its indices):
   - no network: Bluetooth LE on, as before (configuration profile);
   - a network and a fabric: the BLE manager is shut down, so its first turn never starts the
     NimBLE host, and after `esp_matter::start()` the controller's and host's memory
     (`esp_bt_mem_release(ESP_BT_MODE_BTDM)`) goes to the heap. A commissioning window advertises
     on the network only;
   - a network and no fabric (owner's decision of 2026-12-09: a Xiaomi-only unit added to Matter
     over Bluetooth LE): the memory stays reserved and Matter's windows advertise over Bluetooth
     LE as well as on the network. Once the unit has a fabric, its window is closed, the NimBLE
     host holds no connection (`ble_gap_conn_foreach_handle()`, not CHIPoBLE's count, which
     misses a peer that is still connecting) and no fail-safe is armed (Apple Home adds a second
     fabric through a window the first one opens), advertising goes off; at a look 5 s or more
     later, with all of that still true, the BLE manager is shut down and the memory goes to the
     heap. A connection, a fail-safe or a window in between cancels the stop
     (`ble_policy_window()`, at every look at the window; `service_ble_stop()`). Found on the
     Dormitor unit: an iPhone connected about 100 ms into a shutdown, the host freed its callout
     pool with a timer still armed, and `esp_timer` faulted in `ble_npl_event_fn_wrapper`.
   The SDK's ESP32 BLE manager starts the NimBLE host at its first turn and cannot start it again
   once shut down. So on a unit without a fabric the host runs from the start, idle and not
   advertising while no window is open, and advertises only while one is (the window manager
   switches advertising). Stopping it at a window's close would leave the next window, the
   panel's included, without Bluetooth LE until a restart. A fabric removed later is not followed
   by Bluetooth LE until a restart. The plan names BLE for a unit without a fabric while its
   window is open.
   The coordinator's guard of the old line's release run 2 crash (the vendor coordinator's
   advertising callback re-armed its timer on the host's event queue after a shutdown had deleted
   it) is taken on every shutdown, at boot and after commissioning: `ble_coordinator_release()`,
   only in a build with `CONFIG_XIAOMI_BLE`, which the release leaves off. Once released, it
   never arms its timer again and never engages. Host tests: `release()` and
   `released_before_engaged()` in `tests/ble_coordinator_test.c`.
3. **One caller of start and stop.** `main/service_manager.c` (host-tested) runs what the plan
   requires and stops what it no longer does, stops before starts, and tries a failed start
   again after 5 s; `main/service_manager_port.c` gives it the LAN service, the Cloud and SNTP,
   and `app_main` calls it once a second in place of the old retries. MIIO LAN starts with an
   address and stops without one (its task leaves within its 1 s receive timeout and frees what
   it held); the Cloud starts with an address and a valid time and stops by closing its session
   and ending both its tasks (its object stays, so the MCU's event sink keeps a valid target).
   SNTP runs on demand only (`time_sync_demand()`), stops after its first sync, and a clock it
   set stays valid when the link goes. Rules come from the schedules and the Auto curve's context
   rules, the time zone from Matter's Time Synchronization (written in this start, or stored).
4. **One `xiaomi` task** (12 KB) in place of `main`'s loop, `miio_lan`, `xiaomi_rpc` and
   `xiaomi_ots` (8 + 12 + 8 + 8 KB): `app_main` returns after the start and hands the loop to it.
   Each second it does what the loop did (Matter, the MCU's snapshot, the service manager, the
   trial image's checks); between seconds it polls MIIO LAN (non-blocking socket, up to four
   datagrams) and the Cloud (one step of its transport, then a waiting request of the session)
   every 20 ms. Starts and stops run on this task too, so neither service needs locks or a
   task's end to be awaited. The UART task's stack goes from 12 to 6 KB: in the simulated pair it
   used 4.2 KB at most, and the MCU update path adds under 1 KB (`-fstack-usage`). A diagnostic
   build (`CONFIG_SERVICE_PLAN_LOG`) prints each task's high-water mark every 30 s
   (`service_stacks:`). In QEMU with LAN serving: heap free 70 KB before, 85 KB after; the
   `xiaomi` task used 3.1 KB of its 12 KB without the Cloud (whose TLS handshake is not reached
   in the closed simulated network, and is what its size is kept for).
5. **Memory peaks do not overlap.** The three updates (ESP32 over MIIO, Matter OTA, MCU) already
   exclude each other: each takes the one maintenance lease of the UART engine
   (`mcu_link_begin_maintenance()`). The remaining peak is the Cloud's TLS handshake (mbedTLS,
   the largest allocation of the firmware's own services). The update wins:
   - the Cloud starts no handshake while an update holds the lease (`mcu_link_update_running()`);
   - an update that starts during a handshake makes it give way at the xiaomi task's next turn
     (20 ms). The Cloud then retries with its usual backoff once the lease is released.
   An established Cloud session stays up during an update. A trial image's block on updates is
   not a lease and does not hold the Cloud back. Host test: `tests/miot_map_3h_test.c`.
   Commissioning wins the same way (Dormitor unit, 2026-12-09: with Bluetooth LE held, the
   Cloud's 16.7 KB input buffer did not fit next to a commissioning session):
   `ble_policy_commissioning()` is true while a fail-safe is armed or a peer is connected over
   Bluetooth LE (PASE comes before the fail-safe), as of the CHIP task's last look at the
   window. The Cloud starts no handshake meanwhile and gives up one under way. An established
   session stays up.


## Bluetooth LE kept for windows: its cost (2026-12-09)

The emulator pair, network profile, window open, LAN running, last plan line:

| Image | free | largest | minimum |
|---|---|---|---|
| Bluetooth LE released (before the heap tuning) | 85,468 | 55,296 | 54,344 |
| Bluetooth LE kept for windows, no fabric (with the heap tuning) | 38,780 | 31,744 | 32,672 |

A Xiaomi-only unit is the one that also runs the Cloud's TLS session, so its largest block during
a real handshake is the figure to watch on a unit ("Measuring TLS"). The window-closed state
could not be measured in the emulator: the boot window lasts longer than the trial's deadline
("The emulator and boot health").

## Heap tuning (2026-12-09)

The old line's bench settings (`sdkconfig.defaults`), each built and measured alone in the
emulator pair against the same base (diagnostic images, last plan line of a 100 s run):

| Build | With a network: free / largest | Configuration profile: free / largest |
|---|---|---|
| base | 85,216 / 38,912 | 25,208 / 24,576 |
| BLE: 2 connections, ACL and MSYS_2 12, 15 controller events | 85,232 / 38,912 | 34,256 / 32,768 |
| Wi-Fi: 6 static receive buffers | 91,960 / 45,056 | 31,932 / 31,744 |

Both are taken: neither changes behaviour toward a peer. The release has one Bluetooth LE
service (Matter's); two connections leave room for the vendor's phone in a build with
`CONFIG_XIAOMI_BLE`. Dynamic Wi-Fi receive buffers stay as they are. The gains above are not
added up: the combined build is measured on its own (section "Combined").

The aim is services that fit with a reasonable margin, not the most free memory.

## Measuring TLS

A diagnostic build (`CONFIG_SERVICE_PLAN_LOG=y`) prints at the end of every handshake of the
Cloud's TLS session one line:

    service_tls: outcome 1, N samples; least free F, least largest block L; minimum since start M

`F` and `L` are the least free heap and the least largest free block seen around each step of
`esp_tls_conn_new_async()` (it advances the handshake one step per call): what stays allocated
between steps, the record buffers above all. A peak inside a step shows only in `M`, the
minimum since the start. Outcome 1 is connected, -1 failed, -2 abandoned (deadline, network,
an update, the enrollment, a commissioner at work). A release image prints nothing.

The same build samples the heap every 10 ms from the runtime's start, on the esp_timer task.
It prints a line at each new low of the largest free block (512 bytes or more below the last
one printed), and one at every PASE or CASE session established, commissioning complete and
fail-safe expiry:

    service_heap: new low, largest block L, free F
    service_commissioning: secure session established; since the last line N samples, least free F, least largest block L; minimum since start M

The CASE line covers Sigma1 to Sigma3, Sigma2 included. In a full log the `new low` lines stand
next to the SDK's own CASE lines. A peak shorter than 10 ms can be missed; `M` cannot.

### Who holds the heap

A bench build with `CONFIG_HEAP_USE_HOOKS=y` (a fragment, never `sdkconfig.defaults`) records
every allocation of 256 bytes or more and its release (`main/heap_trace_hooks.c`). After each
`service_heap: new low` line it prints the bytes held per caller, one `HH bytes pc pc pc` line each.
`tools/heap-holders.py LOG ELF` takes the block printed at the lowest largest block and names
the callers. The emulator cannot stand in for this: its Bluetooth LE controller is outside the
chip, so the controller's own allocations (19.8 KB on the Dormitor unit) never happen there.

### The emulator and boot health

The emulated unit starts an image on trial with a network and a LAN token that nobody holds.
Boot health restarts it at its deadline and, after three starts, would give it back
([BOOT_HEALTH.md](BOOT_HEALTH.md)). Long runs in the emulator therefore restart after a few
minutes by design: this is not a fault of the firmware. Measured 2026-12-09, the first restart
came about 7 minutes after power-on, on the images before and after that day's changes.
