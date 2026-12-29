# Cooperative Auto over the emulated UART

[Run the suite](run.sh) with a read-only MCU checkout containing the commit in
[mcu-revision.txt](mcu-revision.txt), the MCU project's Rust toolchain and
`flip-link`, a C11 compiler, Python 3.11 and OpenSSL. The test pin is independent
of the [release MCU pin](../../mcu-revision.txt). Nothing is flashed or installed.

```sh
MCU_ROOT=/path/to/Xiaomi-STM32-Embassy sim/cooperative/run.sh
```

The launcher extracts the exact MCU commit into `build/cooperative/<sha>/source`.
It compares [the ESP32 fixture](../../tests/EXTERNAL_AIR_V1.tsv) byte for byte
with the extracted file. A controller update requires reviewing the contract and
the vectors together. The simulator comes from the locked MCU harness dependencies.
An archive has no Git identity, so the build component of 91:5 is zero.

## What runs

1. **Controller firmware with a scripted radio.** The upstream
   `cooperative_auto` suite runs on the five packed OLED images. Its 17-row
   trace starts on a newly booted controller with an armed link, panel on,
   Auto and only a local H43 reading of 12. It checks all UART responses
   within 30 virtual seconds. Other cases compare OLED memory to reference
   pixels, exercise motor protection and sensor failure, and measure stack
   writes and supervisor intervals under a full registry and passive capture.
2. **ESP32 C code with controller firmware.** [The host build](build-radio.sh)
   includes the unified product mapping, MIIO UART wrapper, protocol scheduler,
   service negotiation and Cooperative Auto queue. [The adapter](radio.c)
   supplies the clock and serial driver. [The board](controller.rs) runs
   the packed Cortex-M image in CortexSim. Every 20 virtual milliseconds the
   test transfers complete lines, including MCU identity, reports, polls,
   commands, results and acknowledgements. An independent test observer uses
   the MCU harness for spot reads between transactions. Only that observer
   moves the read cursor immediately before the deliberate disconnect.
3. **Two controllers.** [The scenarios](scenarios.py) give the 3H and 4 Pro
   independently loaded radio libraries, separate CortexSim processes,
   clocks and sensor streams. The 3H's H43 sends 12. The 4 Pro's H44 sends
   20 with layout 1. Its local compatibility word 80 and local index 39
   are checked separately. Both controllers also receive synthetic ALPSTUGA
   observations of 34. Each peer's input is drawn from the other's local
   ESP32 snapshot, cross-checked against its physical sensor property.

These tests exercise **Auto policy revision 1** at the pinned MCU commit.
[Revision 2](../../docs/COOPERATIVE_AUTO.md#physical-readings) also accepts
separate reports from the same ID while both readings are valid. The
following assertions describe the older controller only.

The test producer alone vouches for the paired sample of 20 and 80. It calls
`air_pair` with that explicit guarantee. Neither the compatibility word nor
91:15 proves sample identity or physical PM10. Another test delivers two
independent reports at the same instant, verifies that no coarse demand
arises and checks that a subsequent single-channel update breaks a valid pair.

The suite checks both expiry orders, loss of a SET result followed by a direct
91:58 read, radio loss during an unconfirmed observation, a cold radio restart,
re-probing, distinct local RPM requests, removal, OLED comparison and
cancellation. The capacity case queues eight registrations
and 48 independent observations at once, alongside the 91:40 diagnostic
descriptor, Identify and the commissioning-window timer. It reports virtual
dispatch latency, including the wait for each poll.

## Measured example

With MCU [`47e4d0fe`](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy/tree/47e4d0fe0350a8f796d50796faf13a46ae58bc3f)
and its pinned CortexSim, all eight controller scenarios passed on each profile.
The full-registry capture case measured the following **MCU** motor supervisor
intervals and stack writes. The simulated door contact stopped the drive
within 1 ms on all five. Untouched stack paint only describes this workload.

| Profile | Median (ns) | Longest (ns) | Deepest write (bytes) | Untouched (bytes) |
| --- | ---: | ---: | ---: | ---: |
| mb3 | 5005393 | 5026143 | 7748 | 217764 |
| meb1 | 5004333 | 5008695 | 18112 | 213936 |
| mb5 | 5004833 | 5008834 | 17712 | 2024 |
| vb4 | 5004833 | 5012375 | 17720 | 2016 |
| za1 | 4997800 | 5001633 | 18224 | 16512 |

The two-controller run measured 1900 RPM and 1360 RPM of pre-ramp demand
on 3H and 4 Pro respectively. Both used 34 for effective PM2.5.
When ALPSTUGA expired first, both fell to 20. When the 4 Pro observation
expired first, 3H kept 34 without a coarse floor. Losing both left 3H at 12.

In the 3H burst the host scheduler dispatched the diagnostic descriptor
after 800 ms, Identify after 2000 ms and the commissioning timer after
3200 ms. Participation followed at 35640 ms. This burst fits the test's
90-second lifetimes. Shorter lifetimes can expire before dispatch.
These figures describe the synthetic load and exclude radio contention.

## Scope of the evidence

The inputs at the binding boundary are synthetic. These tests exercise neither
CASE and subscription establishment nor the Xtensa image, RTOS scheduling,
radio coexistence, physical fan response or display hardware. The 4 Pro's
initial power command is explicit test setup. All controllers run offline.
The thirty-second limit applies only to the 17-vector trace.

After a complete run, rebuild just the host library and run selected exchanges
against the existing board images with the following commands.

```sh
export AIR_BUILD="$PWD/build/cooperative/$(cat sim/cooperative/mcu-revision.txt)"
sim/cooperative/build-radio.sh "$AIR_BUILD"
python3 -B sim/cooperative/scenarios.py -v -k two_purifiers
```
