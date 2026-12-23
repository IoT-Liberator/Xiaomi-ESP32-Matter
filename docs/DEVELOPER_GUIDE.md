# Developer guide

Start with the [product table](PRODUCTS.md) to choose one of the five
purifier applications or the MJSTG1 robot. Use [Matter features](MATTER_FEATURES.md)
and [RVC mapping](../robot/docs/RVC_MAPPING.md) to check which interface
owns a control before changing its behavior.

## Build the selected profile

Use the [purifier build guide](BUILDING.md) or [robot FULL recipe](../robot/README.md#build-and-tests).
The repository pins ESP-IDF 6.0.3, ESP-Matter 1.6.1 and connectedhomeip in
[sdk-versions.json](../sdk-versions.json). Managed components use
[dependencies.lock](../dependencies.lock). Both applications read the
[release version](../CMakeLists.txt) from the repository root.

The purifier [build helper](../tools/build-firmware.sh) stages a source copy
in a path without spaces and regenerates the configuration from defaults.
Its usual output is `build-matter/`. The [robot helper](../tools/build-rvc-release.sh)
exports FULL artifacts to `build-rvc-release/`. Neither command flashes a device.

## Run local checks

From the repository root, use the commands relevant to your change.

```sh
python3 -B tools/release-version.py --defaults
bash tools/lint.sh
CC=clang bash tools/run-host-tests.sh --sanitize --coverage
bash tools/run-wifi-broker-tests.sh --sanitize
bash tools/run-onboarding-rpc-tests.sh --sanitize
bash robot/tests/run.sh
bash tools/run-rvc-miot-tests.sh --sanitize
```

The host suite covers UART parsing, model mappings, Matter conversions,
storage and update logic. The [broker tests](../tests/wifi_broker_test.cpp)
exercise persistence across simulated restarts. Onboarding RPC tests cover
authenticated LAN dispatch. Testing the [administrator command](MIIO_LAN_TOKEN_MATTER.md)
through a real controller requires a commissioned Matter fabric.

For integration, the [3H suite](../sim/cortexsim/README.md) connects the ESP32
sender to a controller in CortexSim. The [other purifier suites](../sim/purifiers/README.md)
exercise candidate images with a simulated peer and an Embassy controller.
The [robot suite](../sim/rvc/README.md) uses a simulated Amicro controller.
Record which profile, build and interface a result covers. A host test cannot
establish controller UI behavior or physical operation.

## Changing the firmware

* **Matter and UART.** [SDK integration](SDK_INTEGRATION.md) describes the
  endpoint bindings and SDK hooks. Compare accepted requests with the
  controller's subsequent state using the [3H UART contract](STOCK_UART_CONTRACT.md)
  or the [robot MIoT table](../robot/docs/MIOT_RPC.md#what-the-mcu-supplies).
* **Image size.** The [size budget](SIZE_BUDGET.md) applies to the two-slot
  release layout. Check the effective SDK configuration with
  [check-sdkconfig.py](../tools/check-sdkconfig.py). Use
  [decimal64.h](../main/decimal64.h) for 64-bit values with the reduced
  formatter. The host suite checks unsupported format strings.
* **Persistent data.** Use [storage_map.h](../main/storage_map.h) for labels
  and partition access. The [storage map](STORAGE_MAP.md) describes the
  manufacturer layout and NVS usage. The [source check](../tools/check-storage-access.py)
  covers shared, purifier and robot code. The purifier build additionally
  routes NVS writes through [matter_store_gate.c](../main/matter_store_gate.c).
  When adding a record that must succeed, account for it in
  [the reserve](../main/matter_store_rule.c) and [the sizing model](../tools/nvs_sizing.py).
