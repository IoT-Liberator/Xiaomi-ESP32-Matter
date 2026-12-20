# Bluetooth LE footprint on ESP32

The [purifier release profiles](../tools/product_catalog.py) build Xiaomi
FE95 and Matter commissioning into a single NimBLE host. The five purifiers
use the same advertising coordinator. MJSTG1 FULL uses Matter BLE and a
[Wi-Fi hotspot](../robot/docs/SOFTAP.md) for Xiaomi setup. The difference
between robot and purifier application sizes includes other product features
and cannot be attributed to FE95 alone.

## What occupies flash and RAM?

| Resource | Current configuration | How to measure |
| --- | --- | --- |
| Flash | One NimBLE stack, Matter GATT and, on purifiers, the [FE95 service and coordinator](XIAOMI_BLE.md). | Compare raw application sizes and the linker map before padding and signing. |
| Static RAM | NimBLE allows two connections, 12 ACL buffers, 12 MSYS_2 blocks and 15 transport events. Wi-Fi reserves six static receive buffers. | Compare DRAM and IRAM totals with the [size budget](SIZE_BUDGET.md). |
| Runtime heap | The controller, active sessions, Wi-Fi traffic and Cloud TLS share memory. | Track both free heap and the largest free block while commissioning, connecting to Cloud and returning to normal operation. |

The [defaults](../sdkconfig.defaults) omit the central and observer roles,
extra advertising fields, optional example services and BLE link pairing.
Matter handles commissioning authentication. FE95 handles its own registration
and login. The [service policy](SERVICE_LIFECYCLE.md) determines when the
radio can release its memory. A configured device with a fabric can boot
without the BLE host while keeping its full firmware image in flash.

## Reading an OTA build report

The normal application slot holds **1,441,792 bytes** (`0x160000`). A signed
image at the largest fitting padding boundary occupies **1,441,780 bytes**.
The 12 bytes left in the slot tell you how much space remains *after padding*.
Code can still grow inside the padding until the next boundary is required.

1. [Build the target](BUILDING.md) with its normal release profile and SDK.
   Use the same profile, toolchain and optimization settings for comparisons.
2. In `verification.json` for purifiers or `robot-verification.json` for
   MJSTG1, compare `signed_app_bytes` with `ota_slot_bytes`. The difference
   is `slot_free_bytes`. The outer OTA package includes additional headers.
3. For purifier builds, use `raw_growth_before_slot_limit_bytes` from the
   [size calculation](../tools/size_budget.py) to estimate the remaining
   code budget. Use the actual signed image to establish fit.
4. For runtime measurements use the [TLS and commissioning diagnostics](SERVICE_LIFECYCLE.md#measuring-tls).
   An emulator with an external BLE controller omits on-chip allocations.
   Radio timing and minimum heap under a phone connection need a board.

The serial full-debug image uses a separate partition layout. Its capacity
does not apply to a two-slot OTA build.
