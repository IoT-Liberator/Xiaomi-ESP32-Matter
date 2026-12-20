# MJSTG1 bench diagnostics

The external board labels the link TX2/RX2. The ESP32 firmware routes UART1 to
GPIO17/GPIO16 at 115200 8N1. J1 is the separate UART0 console. The protocol
engine counts the frames it receives from the MCU and the replies it sends.
Neither the console nor the RPC publishes raw serial text, property values,
map points, cleaning history or pairing data as part of these statistics.

## Reading the J1 console

On MJSTG1, public application messages use ESP-IDF's Log V1 format.
The first number is the ESP log timestamp in milliseconds. Each record ends
with the ANSI reset sequence before the line ending. The host logger keeps
the bytes intact and appends its own dated session boundary when it starts.

| Level | Terminal color | Use |
| --- | --- | --- |
| D | Default | Periodic heap, stack, UART and cache samples, cancelled requests |
| I | Green | Startup, commissioning, connection events and completed writes or actions |
| W | Yellow | Rejected or expired requests and recovery events |
| E | Red | I/O failures, UART loss, configuration, storage and startup failures |

For example, the plain text of a startup line is `I (123) rvc: RVC-B9 MJSTG1 reset=3`.
The [RVC console](../main/rvc_console.h) uses IDF's format and clock with
a single ROM output call per record. SDK logs that may contain network
or device identifiers stay muted. This applies to the ESP application only.
The ROM, Xiaomi bootloader and MCU serial protocol keep their own formats.
The simulator accepts unprefixed messages and colored records.

## Build and read

Run from the repository root with the pinned SDK active.

```sh
(cd robot && idf.py -B build-diag -DRVC_UART_DIAGNOSTICS=ON build)
python3 -B tools/rvc_uart_stats.py --address 192.0.2.1 --watch
```

Replace the example address with the IPv4 address of the enrolled unit.
The reader asks for the existing miIO LAN token at the terminal with echo off.
It prints one JSON record every three seconds until Ctrl-C. Omit `--watch` for one read.
Each read occupies one of 64 shared replay records for 120 seconds. At one read
per second the history fills before the first record expires.
The unit needs a working station and LAN enrollment. On 0.9.2, a Matter
administrator can use the [local access command](../../docs/MIIO_LAN_TOKEN_MATTER.md)
from an existing fabric.

`rvc.get_uart_stats` accepts absent parameters or an empty array through the
existing authenticated miIO LAN transport. The FULL release enables it. The
default developer build omits it unless `RVC_UART_DIAGNOSTICS=ON`.
The temporary J1 build omits the entire LAN service. Enabling diagnostics there
still adds the numeric `RVC-UART` line to the regular ten-second J1 sample.
The reader never subscribes to a feed and the firmware never pushes packets.

## Interpreting a sample

| Fields | Meaning |
| --- | --- |
| `rx_lines`, `tx_lines` | CR terminators received, including malformed input, and complete replies accepted by the transport |
| `polls`, `reports`, `events` | Valid get_down requests, property notifications with at least one accepted value and events accepted by the robot profile |
| `rx_errors` | Loss notifications processed by the shared transport |
| `fifo_overflow`, `buffer_full`, `parity_errors`, `frame_errors`, `breaks` | Driver events by type. These count observations, not missing bytes. |
| `malformed`, `refused`, `abandoned` | Malformed lines, values the profile refused and reads abandoned at their deadline |
| `queue_depth`, `completions` | Current queue depth and completed active requests |
| `last_op`, `last_outcome` | GET/SET/ACTION = 0/1/2. Done/rejected/expired/I/O error/cancelled = 0/1/2/3/4. Both are −1 before the first completion. |
| `siid`, `iid` | First service and property or action of the most recently completed request, zero before completion |
| `readback_seen`, `age_ms` | Readback present (0/1) and elapsed milliseconds modulo 2³² since readback, or −1 when absent |
| `have` | Bit mask of the eight Matter projection fields in the [RVC model](../main/rvc_model.h), sampled separately from the transport counters |

Counters are unsigned and restart with the ESP32. Compare successive readings
from the same boot. A static nonzero error counter says nothing about the
current error rate. A full bit mask shows coverage, not freshness. A read
never queues a new MCU request. Several operations can complete between reads,
so these samples cannot reconstruct a complete command sequence.

## Network migration

When opening an existing journal, the shared broker uses its recovery decision.
An empty journal written by a reset takes precedence over bootstrap data.
On first use the SDK station pair has priority. Otherwise the robot can import
the 96-byte `rvc-sta-v1` profile committed by a legacy build or J1. It takes
precedence over an old stock or IDF network when a Matter fabric already exists.
Without a fabric the stock or IDF choice wins if present. The original J1 record
is retained for rollback. Importing it changes only the station fields and
cannot create a Xiaomi account or a LAN enrollment.

## Onboard Amicro

Use this dedicated build only on an isolated Wi-Fi board. It replaces the
external UART1 driver with a volatile [C peer](../../sim/rvc/bench_peer.c)
and keeps the normal MIoT parser, queue, task, Wi-Fi broker and RVC endpoint.
The simulated values are visible to the paired Matter controller. They must
never be interpreted as measurements from a robot. The peer begins idle
with 84% battery, handles the eight RVC properties and schedules a simulated
arrival 12 seconds after an accepted Go Home. It has no additional network
listener. J1 reports `RVC-LAB synthetic_amicro uart1=off` on boot.

```sh
bash robot/tests/run-bench-peer.sh
(cd robot && idf.py -B build-peer -DRVC_BENCH_AMICRO=ON -DRVC_UART_DIAGNOSTICS=ON build)
python3 -B -m sim.rvc.onboard --build robot/build-peer
```

The simulator reads the synthetic status and checks that no byte goes to
external UART1. Restore a build with `RVC_BENCH_AMICRO=OFF` before connecting
the actual robot. The regular diagnostic image reports no battery value
when the external MCU is absent.

## Reading memory samples

`RVC-MEM` reports internal byte-addressable memory in bytes. Read
`internal_min` as a per-boot low-water mark and `largest` as the largest
currently available allocation. `ble_off` reports policy state. The size of
the actual memory gain also depends on the radio and the workload.
`RVC-B9 stack_min` gives the remaining stack high-water margins in bytes.
An unplugged UART exercises fewer paths than an Amicro session.

## Reading a watchdog reset

On the first boot after a recognized watchdog reset, look for the
`RVC-B9 MJSTG1 reset=...` line followed by a record such as
`RVC-B9 watchdog tasks=1 age_ms=10007 timeout_ms=10000`. The diagnostic
LAN method returns the same information as `reset_reason`, `wdt_tasks`,
`wdt_age_ms` and `wdt_timeout_ms`. Older versions can omit this whole group.

See [task watchdogs](TASK_WATCHDOG.md) for the monitored tasks, limits and
reset handling. For example, a mask of 1 in the line above identifies
`miot_ascii`, which last made progress 10007 ms before the watchdog fired.
A mask of 2 indicates CPU starvation without identifying the task occupying
the CPU. A zero mask means there is no matching retained record.
