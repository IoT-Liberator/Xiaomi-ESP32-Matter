# Remaining gaps before an ESP32 Matter replacement

Updated 2026-09-09. Evidence: [STOCK_UART_CONTRACT.md](STOCK_UART_CONTRACT.md).
“Recovered” initially meant static evidence from one dump. The [external R&D](EXTERNAL_UART_RESEARCH.md) now adds pinned implementations, published model schemas and reported mb3 operation; none is a measurement on this owner's device.

| Area | Recovered evidence | Remaining gap / next evidence |
|---|---|---|
| Electrical transport | UART1, 115200, TX17/RX16, 8N1 configuration | Confirm board revision and actual bidirectional capture |
| Framing | Implemented codec and host replay regressions | Confirm physical RX timing/error behavior |
| RPC | Typed requests, bounded deadlines, diagnostics, non-ambiguous recovery and retained quarantine implemented | Actual MCU timing and a qualified peer-reset boundary for ambiguous replies |
| Boot identity | Model/version queries; external MCU-version request and startup initialization | Capture actual mb3 order; do not import deerma-specific ordering as mandatory |
| Offline telemetry | Local ack independent of cloud; external periodic get_properties polling | Verify initial snapshot latency, report cadence and freshness |
| Events | Grammar, local acknowledgement and four published event IDs | Observe actual emission, button values and polarity; keep property/event namespaces separate |
| AQI heartbeat / MCU watchdog | External mb3 implementations use 13:9=60 every 60 s; schema names AQI heartbeat; reboot cause 15:6 known | Distinguish sampling behavior from whole-MCU watchdog; measure expiry effects |
| Purifier map | Published 55/57-property schemas; typed research profile and external mb3 mappings | Verify MCU revision; resolve 15:10 access, filter-reset args, and differing fan-control paths |
| Network UI | Six state tokens and change notifications | How display/pairing buttons react to local/Matter-ready versus cloud states |
| Time | Epoch/calendar formats; community mb3 operation reported with time 0 fallback | Validate any time-dependent features and actual boot behavior |
| Lifecycle | Deferred reboot; `restore` (sent by a stock MCU for both two-button gestures) and the authenticated vendor command both factory-reset this firmware | Capture real button gestures; test persistence and each reset path |
| MCU update | Staged-image validation; partition erased in dump. A sender for the bootloader's window, an image store and a LAN delivery exist for the image whose MCU runs this project's firmware, host-tested against a model ([MCU_UPDATE.md](MCU_UPDATE.md)) | The sender updated the STM32 through the stock bootloader on a real 3H (2026-12-11); how the stock application enters its bootloader is not recorded |
| ESP32 bringup | Both mb3 configs select unicore and special MAC handling | Confirm our module and equivalent ESP-IDF setup; preserve identity coherence |
| Ghidra evidence | Four ESP32 imports; no STM32 image/listing comments | Repair misleading names/signatures only where needed; acquire missing MCU evidence |
| Runtime | Real Matter endpoints, commissioning, OTA, HEPA/operational/energy, bindings and schedules implemented | Hardware/controller qualification, memory headroom and complete panel-event parity |
| Flash/OTA | Signed native build for the manufacturer's partition layout verified; retained-key release pipeline prepared | Return to the previous slot after a failed start and protected release environment/key setup on hardware; the first installation and the return to the stock firmware worked on a real 3H (2026-12-11) |

## Capture plan that closes the largest unknowns

Use two separately identified directions with timestamps; retain raw bytes alongside
human-readable lines. A decoded text transcript without timing cannot establish
poll intervals, deadlines or reset sequences. These are planned observations, not
operations performed or authorized by this analysis.

1. Cold boot through stable idle: identity/version/configuration, `get_down` cadence,
   initial properties, network notifications and time requests.
2. Existing stock firmware while its network is unavailable: continued telemetry,
   idle polling and any restart/timeout evidence.
3. Ordinary front-panel controls: power, mode and manual level, correlated with
   property/event reports and motor response.
4. The existing pairing/reset gestures: the stock v17 MCU is taken to send `restore` for both
   the five- and the fifteen-second gesture, which this firmware answers with a factory reset;
   confirm the command, the reply and the subsequent boot behavior. This observation
   changes device state and is a separate owner-controlled step.
5. Owner-controlled fault observations, without bypassing interlocks: identify
   reported fault properties/events and recovery. This is not needed to decode
   the serial framing, but is needed before claiming a complete replacement.

The protocol engine and host replay tests are now implemented; see [implementation evidence](TRANSPORT_IMPLEMENTATION.md).
They should be explicitly marked as an unqualified prototype and keep model-specific
assumptions separate from the proven transport grammar. The 13:9 compatibility write now has external evidence; its semantics and hardware expiry effect remain unqualified. Do not invent other watchdog or safety writes.

Current implementation policy: [LIFECYCLE_RECOVERY.md](LIFECYCLE_RECOVERY.md). Native/host evidence does not close hardware gaps.
