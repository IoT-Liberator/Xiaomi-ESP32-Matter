# ESP32 Matter integration

## Pinned SDK pair

This firmware uses **ESP-Matter release/v1.6.1** at `ce699aebe332df35bda1c656aa9f8d3c65d940d8`, its connectedhomeip submodule `0998b87db7aeed765852b778e79cb7d2afb1f909`, and **ESP-IDF v6.0.3**, `76f5dedd9950a3012fee8fb7d5586df21fc67802`: the newest patch release of the v6.0 line that the release branch recommends (v6.0.2 in its README).

Checked on 2026-12-06 (the previous pair, ESP-Matter release/v1.6 with ESP-IDF v5.5.5, was checked on 2026-09-09). IDF and CHIP must not be upgraded independently. `sdk-versions.json` and `tools/check-sdk.py` enforce the exact pair. Sources: [release README](https://github.com/espressif/esp-matter/blob/ce699aebe332df35bda1c656aa9f8d3c65d940d8/README.md), [upstream main](https://github.com/espressif/esp-matter/blob/main/README.md).

What ESP-IDF 6 changed for this firmware:

- **mbedTLS 4.** The legacy low-level crypto calls are gone. AES-128-CBC and MD5 of MIIO, the
  HMAC-SHA256 of the stock identity, SHA-256 and ECDSA P-256 of the MCU images, the SHA-256 of
  boot health and the MD5 and SHA-256 of the Xiaomi OTA use the PSA Crypto API, with volatile
  keys destroyed after each use. `mbedtls_platform_zeroize` stays. The host tests keep OpenSSL.
- **cJSON** left ESP-IDF: `espressif/cjson` from the component registry (`main/idf_component.yml`),
  the version esp-matter requires anyway.
- **Group key sets.** connectedhomeip's ESP32 Kconfig default of
  `CONFIG_MAX_GROUP_KEYS_PER_FABRIC` became 4; `sdkconfig.defaults` keeps 3, the value the
  reserve of Matter storage was computed for.
- **unused-clusters.patch** follows the new esp-matter CMake: esp-matter now selects its own
  cluster directories by `CONFIG_SUPPORT_*`, so the patch only gates the level control and color
  control codegen directories.
- **SAE PWE numbering.** `wifi_sae_pwe_method_t` now starts with `WPA3_SAE_PWE_UNSPECIFIED`, so
  hunt-and-peck, hash-to-element and both are 1, 2 and 3. The Wi-Fi broker journal keeps its own
  0, 1, 2 (`main/wifi_broker.h`) and `main/wifi_broker_platform.cpp` maps the two both ways;
  unspecified is read as both. Until this was mapped, a station that never stored a policy
  reported 3, the journal refused it, and the first start of a unit taken over from the stock
  firmware failed (Matter did not start, and boot health gave the unit back after three starts).
- **What the driver keeps of a station policy.** `esp_wifi_set_config()` stores an "open"
  authentication floor with a WPA2-length password as WPA2-PSK, a mixed floor as its stronger
  half, an RSSI floor of 0 or more as -127 (`wifi_scan_threshold_t`), and a listen interval of 0
  as its default, 3 (`wifi_sta_config_t.listen_interval`). The broker's readback
  after applying a state accepts either what it asked for or that (`driver_kept()` in
  `main/wifi_broker_platform.cpp`); the journal keeps what was asked. Before, any network with a
  password failed the readback, and with it the start of the Matter stack; and the state a factory
  reset leaves (no network, a listen interval of 0) failed it at every start after the reset, so
  a reset unit never started Matter or its Bluetooth LE again (found on a development board,
  2026-12-08). The host fixture now changes the policy the same way.
- **The stock firmware's Wi-Fi mode.** The stock firmware leaves the driver's mode as soft-AP
  in `nvs.net80211`, the driver starts in it, and the SDK's connectivity manager adds the station
  (soft-AP and station). This image is built without a soft-AP
  (`CONFIG_ESP_WIFI_SOFTAP_SUPPORT=n`), and the driver refuses to start in that mode
  (`ESP_ERR_INVALID_ARG`): the broker took that for an uncertain storage outcome and restarted the
  unit at every start, and boot health gave it back to the stock firmware after three. The
  broker's start (`threeh_wifi_boot()`) now sets the station mode, after `apply()` chose RAM
  storage, so the stock setting stays in `nvs.net80211` for a return to the stock firmware. Found
  on a development board started on a copy of a stock unit's flash; an emulator without a radio
  could not show it.

## Clean SDK bootstrap and Python

`./tools/setup-sdk.sh /path/without/spaces` requires **Python >= 3.11** on `PATH` (CHIP's
pinned `mobly==1.13` needs it). Both build and release workflows select **3.11.15** with
`actions/setup-python`; setup checks the interpreter before creating directories or downloading
the SDK, fails below 3.11, and prints a warning for any other 3.x so you know the resulting
virtual environments are not byte-identical to CI. To reproduce CI exactly, put `python3.11`
first on `PATH` (e.g. `PATH="$(dirname "$(command -v python3.11)"):$PATH"`). A fresh local
check can isolate IDF's tools and virtual environments as well as the SDK checkouts:

```sh
# Prefer Python 3.11.15 on PATH to match CI; newer interpreters work with a warning.
sdk_check=/tmp/3h-sdk-ci-check-$RANDOM
export IDF_TOOLS_PATH="$sdk_check/idf-tools"
./tools/setup-sdk.sh "$sdk_check"
sdk_check=$(cd "$sdk_check" && pwd -P)
. "$sdk_check/esp-idf/export.sh"
. "$sdk_check/esp-matter/export.sh"
MATTER_BUILD_STAGE="$sdk_check/firmware-stage" ./tools/build-firmware.sh
python3 tools/verify-firmware.py
# After validation, leave the environment and delete the temporary SDK/tools/stage.
```

Setup resolves the SDK root to its physical path before invoking upstream scripts. This
keeps Pigweed/GN source labels consistent when `/tmp` is a symlink to `/private/tmp` on macOS;
otherwise clean bootstrap can fail at `pw_log:impl` with a `pw_build_LINK_DEPS` assertion.
Setup also sets `ESP_MATTER_PATH` explicitly before sourcing ESP-Matter's export script:
upstream reads that variable without an unset fallback, which otherwise fails under our
`set -u` on a clean shell (or selects a previously exported SDK).

A failed clean installation
used Ubuntu 22.04's Python 3.10. At the exact commits above:

- ESP-Matter's [install.sh](https://github.com/espressif/esp-matter/blob/1e0e4bcd501235a695fd3f9699aa1980824fb2b0/install.sh)
  sources CHIP's `scripts/bootstrap.sh -p all,esp32` even with `--no-host-tool`.
- CHIP's [environment.json](https://github.com/espressif/connectedhomeip/blob/93abd8e6891bb578ea63254fb29d099936f345c8/scripts/setup/environment.json)
  runs Pigweed's GN target `:python_packages.install`. The root `BUILD.gn` unconditionally
  includes `integrations/mobly:chip_mobly` and `scripts/tests/requirements.txt` in its
  `matter_build_venv`. The `-p esp32` option only filters *additional* pip requirements
  after that GN environment has been built; it cannot exclude Mobly.
- CHIP's [constraints.txt](https://github.com/espressif/connectedhomeip/blob/93abd8e6891bb578ea63254fb29d099936f345c8/scripts/setup/constraints.txt)
  pins `mobly==1.13`, whose [package metadata](https://pypi.org/project/mobly/1.13/)
  requires Python >=3.11. There is no eligible candidate on 3.10, hence pip-tools reports
  `ResolutionImpossible` for `mobly`. This is an interpreter incompatibility, not a
  resolver-version regression. Pigweed already installs constrained `pip==23.2.1`,
  `setuptools==68.0.0` and `pip-tools==7.0.0` inside its own environment; pinning the
  outer pip cannot override that requirement.
- ESP-Matter's [.gitlab-ci.yml](https://github.com/espressif/esp-matter/blob/1e0e4bcd501235a695fd3f9699aa1980824fb2b0/.gitlab-ci.yml)
  uses `--no-host-tool --no-bootstrap` and links a preinstalled CHIP tree from its
  `espressif/chip-idf` image. Its `tools/docker/chip_idf/Dockerfile` bootstraps that tree
  with `-p all,esp32` when building the image. This cached environment does not establish
  that a fresh Python 3.10 bootstrap works.

Selecting a compatible, exact CI interpreter removes the impossible Python-version
requirement while retaining upstream's bootstrap and dependency constraints. No SDK commit,
SDK source patch, hash check or pip constraint changes are required. This fixes interpreter
selection deterministically; upstream requirements without exact pins still depend on the
package index, so it is not a fully locked or offline Python environment.

Validated on 2026-10-27 with Python 3.11.15 on macOS arm64: setup in a new temporary
directory with isolated IDF tools, firmware build using that SDK, firmware verification,
host tests (also with sanitizers/coverage), lint and workflow `actionlint` all exited 0.
Temporary SDKs were removed. The updated Ubuntu Actions run remains to be executed.

## Active broker SDK patch (0.7.0)

The exact pinned CHIP tree additionally requires `tools/sdk-patches/wifi-broker.patch`.
`tools/apply-sdk-patches.py` verifies before/after hashes from `sdk-patches.json`, refuses unknown
or partial edits and accepts an already matching patch. Setup/build apply it and `check-sdk.py`
verifies installed source contents as well as commit IDs. The patch provides early station
ownership, checked joint fabric/WLAN receipts, deferred recovery and reset hooks. See
[WIFI_BROKER.md](WIFI_BROKER.md) for operation and recovery limits.

## Unused clusters SDK patch

The exact pinned esp-matter tree additionally requires `tools/sdk-patches/unused-clusters.patch`,
applied and verified by the same tools: `sdk-patches.json` names its two files under
`esp_matter`, each checkout is patched only from exactly its pinned content, and nothing is
changed when either checkout is in a state the file does not name. The patch makes
`zap_common/zap-generated/gen_config.h` define the plugin macros of Level Control, Scenes
Management and Colour Control only where `CONFIG_SUPPORT_LEVEL_CONTROL_CLUSTER`,
`CONFIG_SUPPORT_SCENES_CLUSTER` and `CONFIG_SUPPORT_COLOR_CONTROL_CLUSTER` are on, and makes
`components/esp_matter/CMakeLists.txt` compile the legacy Level Control server and the scenes
glue only then. With the options on, which is esp-matter's default, nothing differs. This
project turns them off: no endpoint has these clusters ([DECISIONS.md](DECISIONS.md),
2026-11-30). `tools/matter_clusters.py`, run by the verifier, holds the clusters and device types
of every image to the endpoint model below.

## Start result SDK patch

`tools/sdk-patches/start-result.patch` adds `esp_matter::chip_init_result()` to the pinned
esp-matter tree: `ESP_OK` once `Server::Init` and the start of every endpoint succeeded,
`ESP_FAIL` when either failed, `ESP_ERR_INVALID_STATE` before the start ran. `esp_matter::start`
itself is unchanged and still returns `ESP_OK` either way, so an image without the MIIO
extensions behaves as before. It touches only `components/esp_matter/esp_matter_core.cpp`, which `sdk-patches.json`
names under `esp_matter` beside the files of the unused clusters patch; the two patches of a
checkout are applied in order, from the pinned state only, and a checkout with one of them but
not the other is refused. The image with the MIIO extensions declares the function itself and does not link against
an SDK without the patch. Its use: the safe mode of the Auto curve endpoints
([AUTO_CURVE.md](AUTO_CURVE.md)).

## Endpoint model

| Endpoint | Device type | Implemented clusters and semantics |
|---|---|---|
| 0 | Root node | Matter identity, access control, fabrics, BLE/Wi-Fi network commissioning, OTA Requestor and Provider client, Time Synchronization + TimeZone |
| 1 | Air Purifier | Identify, OnOff, FanControl (Auto + MultiSpeed + Step), ModeSelect, HEPA, OperationalState, Groups, Binding + PM client, development vendor cluster `0xFFF20000` |
| 2 | Air Quality Sensor | AirQuality plus PM2.5 numeric concentration, µg/m³, nullable before telemetry/after expiry |
| 3 | Temperature Sensor | Nullable measured temperature in 0.01°C |
| 4 | Humidity Sensor | Nullable relative humidity in 0.01% |
| 5 | Electrical Sensor | Node PowerTopology, estimated AC active power and session cumulative imported energy |

OnOff and ModeSelect commands enqueue validated UART requests; their state attributes change on STM32 feedback. FanControl's Setting attributes represent accepted requests, while confirmed STM32 reports reconcile them. No boot defaults are written into STM32.

Matter speed 0 switches power off. Speeds 1–15 map to Xiaomi favorite 0–14 and batch power-on, Favorite mode, and level. Percent→speed uses `ceil(percent*15/100)`; speed→percent uses `floor(speed*100/15)`, matching the pinned FanControl server. Modes 0/1/2/3 mean Auto/Sleep/Favorite/Preset; logical mode 4 is Auto external. Preset's confirmed `2:4` selects Low/Medium/High.

Current fan speed is derived from fresh RPM using the user-approved provisional linear model, with an explicit estimates flag. It is not inferred from the stored Favorite setting. Non-nullable Current attributes return Failure without valid model inputs; the raw measured RPM remains exposed separately. Physical calibration is deferred.

AirQuality uses an explicitly selected EEA or US instantaneous PM-only band policy. This is not regulatory AQI. A nominal one-minute mean/peak, HEPA condition, operational faults, external Auto, local schedules and estimated electrical telemetry are described in [MATTER_FEATURES.md](MATTER_FEATURES.md), including all new vendor attributes and limitations.

The vendor cluster has:0 ChildLock(bool,RW),1 DisplayBrightness(0bright/1dim/2off,RW),2 FilterLifePercent(nullable u8,RO),3 FilterHours(nullable u32,RO),4 MotorRPM(nullable u16,RO),5 MCUFault(nullable u8,RO),6 CoreTelemetryValid(bool,RO),7 CurrentSpeedValid(bool,RO). These development IDs use the configured test VID. Filter reset and ambiguous motor/manual-level writes remain disabled. Fault codes are exposed without inventing door polarity or safety actions; STM32 retains its interlocks.

## Concurrency and readback

UART callbacks never call CHIP. The application snapshots the locked UART cache, then overwrites a one-element queue and schedules at most one pending CHIP work item. All attribute/server changes occur in the CHIP task. Direct FanControl setters do not dispatch UART commands. A reporting guard prevents vendor attribute feedback loops.

Core polling runs every 5 seconds with every third poll reserved for filter/display/lock/RPM. Samples expire after 180 seconds using wrap-safe timestamps. Sensor-specific MCU faults invalidate affected values. OnOff Toggle additionally requires a matched power GET following any power SET and an idle transport, so SET acknowledgement or elapsed time cannot substitute for readback.

## Commissioning

No tool writes commissioning data: the unit draws its own commissioning record at its first start, and all units present one test attestation chain that is compiled into the image (VID`0xFFF2`, PID`0x8001`; development attestation, not product certification). The owner reads the onboarding payload from the unit over MIIO LAN. Which providers serve what, how the random numbers are obtained before the radio is up, what the common attestation key means and what is unverified: [FACTORY_DATA.md](FACTORY_DATA.md).

No default example PIN is enabled. Before starting Matter the image checks the commissioning fields, the certificates and that the attestation key signs. If the record cannot be made or read, UART service keeps running and commissioning stays disabled. Nothing of the record is logged; SDK onboarding diagnostics must also be treated as credentials.

The SDK owns BLE discovery and Wi-Fi provisioning. NVS stores fabrics and network credentials. Removing the last fabric opens a 300-second DNS-SD commissioning window while retaining Wi-Fi, as in the upstream example. Further windows can be opened by a commissioned administrator. No unverified STM32 button reset sequence is attached. The legacy MCU network indicator uses `cloud` for a connected local Matter fabric plus Wi-Fi; it does not assert Xiaomi cloud connectivity.

## Signed OTA and boot confirmation

The image is built for the manufacturer's partition table, with its two 0x160000-byte application slots ([STORAGE_MAP.md](STORAGE_MAP.md)); it is an application image, and the table and bootloader of a unit stay. It has not been installed on anything. Keep a full stock backup and separately preserve original manufacturing data before any hardware work. No flash or eFuse operation is performed by these tools.

OTA uses IDF ECDSA P-256 signed applications without hardware Secure Boot. This works with older ESP32 revisions, verifies downloaded images through `esp_ota_end`, and does not burn eFuses. It does not protect against an attacker physically replacing flash. OTA signing keys are separate from DAC and commissioning credentials and must be retained privately to produce subsequent accepted updates.

The Matter OTA container wraps the signed app, with matching VID/PID and an increasing numeric software version. `tools/verify-firmware.py` checks effective configuration, signature, payload identity, slot size, and rejection after deliberate payload corruption. It also fails when the signed app does not fit the 0x160000 application slot of the stock layout, and reports raw size, headroom and static memory; see [SIZE_BUDGET.md](SIZE_BUDGET.md).

The custom requestor driver requires synchronized time before download and at delayed download/apply execution; provider consent hints cannot bypass the gate. It uses the SNTP EventGroup nonblocking read. Its custom timers are cancelled when an update is cancelled. Because the pinned SDK binds the driver at `kDnssdInitialized`, implementation pointers are installed before `esp_matter::start()`; the current header says after start, but that introduces a race on already provisioned devices. This source-specific adaptation is covered by the SDK pin and must be reviewed on upgrades.

A new image is confirmed only after Matter initialization and a correctly matched core GET with all statuses successful, with UART still synchronized. Initialization failure or failure to pass this local gate within 60 seconds, three starts in a row, makes the application select the previous slot again ([BOOT_HEALTH.md](BOOT_HEALTH.md)). Network connectivity and SNTP are not required for boot confirmation. This is a startup health gate, not a substitute for command-path hardware testing.

## Validation boundaries

Native compilation, host parser/mapping/bridge tests and signature/container checks validate software artifacts. They do not demonstrate BLE pairing, controller interoperability, UART wiring on the owner's unit, real OTA apply/rollback or4MiB flash health. On real 3H units (2026-12-11) Matter commissioning with Apple Home, the UART link to the MCU, updates over the LAN and the return to the stock firmware worked; the rest of the hardware qualification remains mandatory before describing this image as a proven drop-in replacement.
