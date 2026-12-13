# Agents.MD — Matter Firmware (ESP-IDF) for Xiaomi Air Purifier 3H

## 0) Project goal
Build a **Matter (Wi-Fi + BLE)** firmware on **ESP32 (Xtensa)** for the **Xiaomi Air Purifier 3H**, keeping the STM32 as the authority for motor/safety and exposing standard Matter capabilities. The firmware runs on ESP-IDF + esp-matter, talks to STM32 over UART (MIoT serial), and ships with CI/CD (GitHub Actions) and a pull-request driven workflow.

## 1) Objectives & deliverables
- **Endpoint 1 – Air Purifier**: `OnOff`, `FanControl` (percent/steps), `ModeSelect` (Auto / Sleep / Manual).
- **Endpoint 2 – Air Quality Sensor**: PM2.5 + locally computed AQI.
- **Endpoint 3 – Temperature & Humidity**: values shared by STM32.
- **ChildLock**: vendor attribute or signaled via `OperationalState`.
- **FilterLife**: percent + hours, exposed as vendor attrs (+ “service required” via `OperationalState`).
- **BLE commissioning to Wi-Fi** (chip-tool / ecosystems).
- **OTA Requestor** (over-the-air updates).
- **Home Location** (attribute to select AQI scale).
- **Time Synchronization** (valid time for schedules/averaging).
- Full CI/CD (build + tests + artifacts + release).
- Documentation: README, HIL guide (hardware-in-loop), Developer Guide (UART/MIoT), Security Notes.

## 2) Architecture (summary)
- **ESP32 (esp-idf + esp-matter)**: Matter server + MIoT UART driver + shadow state.
- **STM32 (stock)**: motor, sensors, interlocks; proprietary, accessed via MIoT serial.
- **Layering**:
  - `miot_uart.*` — framing, RX/TX queue, heartbeat.
  - `miot_map_3h.*` — MIoT ↔ shadow ↔ Matter mapping.
  - `matter_endpoints.*` — endpoints/clusters definition + callbacks.
  - `power_model.*` (optional) — W/Wh estimation for future `Electrical*Measurement`.

## 3) Matter model & MIoT mapping (baseline)
**Endpoint 1 – Air Purifier**
- `OnOff.OnOff` ↔ MIoT 2/2 (power).
- `FanControl`:
  - `SpeedSetting` 0..14 ↔ MIoT 10/10 (favorite_level).
  - `PercentSetting/Current` 0..100 (derived from 0..14).
- `ModeSelect.CurrentMode` {0 Auto, 1 Sleep, 2 Manual(Favorite)} ↔ MIoT 2/5 (mode).
- `OperationalState`:
  - Faults / service-required based on FilterLife & door-open signals.

**Endpoint 2 – Air Quality Sensor**
- `PM2_5 Concentration Measurement.MeasuredValue` ↔ MIoT 3/6 (µg/m³).
- `AirQuality.AirQuality` (enum) — derived from locally computed AQI.
- `HomeLocation` (from Basic Information ext.) — selects AQI formula (e.g., EU/US).

**Endpoint 3 – Temp & Humidity**
- `TemperatureMeasurement.MeasuredValue` ↔ MIoT 3/8 (°C).
- `RelativeHumidityMeasurement.MeasuredValue` ↔ MIoT 3/7 (%).

**Vendor cluster (EP1)**
- `ChildLock` ↔ MIoT 7/1 (bool).
- `DisplayBrightness` ↔ MIoT 6/1 (enum 0/1/2).
- `FilterLifePercent` ↔ MIoT 4/3; `FilterHours` ↔ 4/5.
- `TotalPurifiedVolume` ↔ MIoT 13/1 (m³) — read-only.

Note: MIoT IDs provided here are the baseline; if HW variants appear, define a `board/mb3-<rev>.json` profile with overrides.

## 4) Repository structure (start)
    firmware-3h-matter/
      .github/
        ISSUE_TEMPLATE/
          bug_report.md
          feature_request.md
        PULL_REQUEST_TEMPLATE.md
        workflows/
          build.yml
          release.yml
      docs/
        README.md
        DEVELOPER_GUIDE.md
        HIL_TESTING.md
        SECURITY_NOTES.md
        MIOT_PROTOCOL.md
      main/
        app_main.c
        matter_endpoints.c      matter_endpoints.h
        miot_uart.c             miot_uart.h
        miot_map_3h.c           miot_map_3h.h
        power_model.c           power_model.h
        vendor_cluster.c        vendor_cluster.h
      components/
        # (optional: abstractions/utilities)
      partitions-stock.csv
      idf_component.yml
      sdkconfig.defaults
      CMakeLists.txt
      LICENSE
      CODEOWNERS

    idf_component.yml (dependency pinning)
      dependencies:
        espressif/esp-matter: "*"
        idf: ">=5.4.0"

## 5) CI/CD — GitHub Actions (build + artifacts + checks)
    .github/workflows/build.yml
      name: Build & Test (ESP-IDF + esp-matter)
      on:
        pull_request:
        push:
          branches: [ main ]
      jobs:
        build:
          runs-on: ubuntu-22.04
          env:
            IDF_VERSION: v5.4.1
          steps:
            - uses: actions/checkout@v4
            - name: Cache esp-idf
              uses: actions/cache@v4
              with:
                path: ~/.espressif
                key: ${{ runner.os }}-idf-${{ env.IDF_VERSION }}
                restore-keys: |
                  ${{ runner.os }}-idf-
            - name: Setup ESP-IDF
              run: |
                mkdir -p ~/.espressif
                git clone -b ${IDF_VERSION} --depth=1 https://github.com/espressif/esp-idf.git ~/esp-idf
                ~/esp-idf/install.sh
                echo ". ~/esp-idf/export.sh" >> $GITHUB_ENV
            - name: Export ESP-IDF
              shell: bash
              run: |
                set -e
                . ~/esp-idf/export.sh
                idf.py --version
            - name: Lint (clang-format)
              run: |
                sudo apt-get update && sudo apt-get install -y clang-format
                ./tools/lint.sh
            - name: Build (esp32)
              run: |
                . ~/esp-idf/export.sh
                idf.py set-target esp32
                idf.py build
            - name: Unit tests (host)
              run: |
                ./tools/run-host-tests.sh
            - name: Upload artifacts
              uses: actions/upload-artifact@v4
              with:
                name: firmware-binaries
                path: |
                  build/bootloader/bootloader.bin
                  build/partition_table/partition-table.bin
                  build/*.bin
                  build/flasher_args.json
                  build/flash_project_args

    .github/workflows/release.yml
      name: Release (tag → assets)
      on:
        push:
          tags:
            - 'v*.*.*'
      jobs:
        release:
          runs-on: ubuntu-22.04
          steps:
            - uses: actions/checkout@v4
            - name: Attach artifacts
              uses: softprops/action-gh-release@v2
              with:
                files: |
                  build/bootloader/bootloader.bin
                  build/partition_table/partition-table.bin
                  build/*.bin
                  build/flasher_args.json
                  build/flash_project_args

## 6) Conventions & quality gates
- **Code style**: clang-format (LLVM style, 100 cols). Runs in CI (`tools/lint.sh`).
- **Conventional Commits**: `feat:`, `fix:`, `build:`, `docs:`, `test:`, `refactor:`, `ci:`.
- **Mandatory reviews**: min 1 reviewer; changes in `main/miot_*` or `matter_*` require 2 reviewers.
- **Coverage**: host tests (MIoT parser, AQI conversions) ≥ 80% lines per module.
- **Security**: no hardcoded secrets; provisioning via standard commissioning; signed OTA.

## 7) Iterative plan (small PRs)
- **M0 — Bootstrap**: repo skeleton, working CI, `idf.py build` passes (mock drivers).
- **M1 — UART driver**: `miot_uart` with minimal parser + shadow state + tasks; host tests over frames.
- **M2 — EP1 minimal**: `OnOff` + `FanControl(SpeedSetting)`; commands → UART; shadow → Matter reports.
- **M3 — ModeSelect**: Auto/Sleep/Manual; percent↔steps quantization; rate-limit + coalesce writes.
- **M4 — EP2 PM2.5 + AQI**: PM2.5 + AirQuality; `HomeLocation` selects AQI formula; unit tests for AQI.
- **M5 — EP3 Temp/RH**: add Temperature/Humidity; periodic reporting with debounce.
- **M6 — Vendor cluster**: ChildLock, FilterLife, DisplayBrightness, TotalVolume; `OperationalState` service-needed.
- **M7 — Commissioning & Time**: BLE pairing, Wi-Fi; SNTP (DHCPv4/6 with fallback) required for time-valid; smooth mode by default.
- **M8 — OTA Requestor**: integrate + OTA Provider (Linux) guide.
- **M9 — Stabilization & Docs**: HIL tests on real purifier; fault thresholds; complete README/Developer Guide.
- **Mx — (optional)**: Electrical Power/Energy Measurement (estimated), DEM/Mode, Energy Calendar (feature flags).

Each milestone = 1+ small PRs; no PR should add two new clusters at once without tests.

## 8) PR template (minimal)
    .github/PULL_REQUEST_TEMPLATE.md
      ### Purpose
      (what this PR solves; issue refs)

      ### Changes
      - [ ] Code
      - [ ] Unit tests (host)
      - [ ] Docs (README/MIOT_PROTOCOL)

      ### Testing
      - [ ] `idf.py build` OK
      - [ ] chip-tool: covered commands (list)
      - [ ] HIL (if applicable): UART log + STM32 behavior

      ### Checklist
      - [ ] Conventional Commit
      - [ ] Clang-format
      - [ ] Rate-limit/coalesce for UART writes
      - [ ] Commissioning/OTA unaffected

## 9) Issue templates (short)
    .github/ISSUE_TEMPLATE/bug_report.md
      ### Expected behavior
      ### Observed behavior
      ### Repro steps
      ### Relevant logs (UART/Matter)
      ### Versions (commit SHA, IDF)

    .github/ISSUE_TEMPLATE/feature_request.md
      ### Problem to solve
      ### Proposal
      ### Impact (clusters/endpoints/MIoT)

## 10) Local build instructions (Developer Guide — condensed)
    # 1) ESP-IDF
    git clone -b v5.4.1 https://github.com/espressif/esp-idf.git
    ./esp-idf/install.sh
    . ./esp-idf/export.sh

    # 2) esp-matter via component manager (from idf_component.yml)
    idf.py set-target esp32
    idf.py build

    # 3) Flash + monitor
    idf.py -p /dev/ttyUSB0 flash monitor

## 11) Commissioning & test (chip-tool)
    # Pair BLE → Wi-Fi
    chip-tool pairing ble-wifi 0x1234 <ssid> <pass> 20202021 3840

    # On/Off
    chip-tool onoff on 0x1234 1
    chip-tool onoff read on-off 0x1234 1

    # FanControl (percent / steps)
    chip-tool fancontrol write percent-setting 50 0x1234 1
    chip-tool fancontrol write speed-setting 7 0x1234 1
    chip-tool fancontrol read percent-current 0x1234 1

    # ModeSelect
    chip-tool modeselect write current-mode 0 0x1234 1   # Auto

    # PM2.5 / AirQuality
    chip-tool pm2_5concentrationmeasurement read measured-value 0x1234 2
    chip-tool airquality read air-quality 0x1234 2

    # Temp / RH
    chip-tool temperaturemeasurement read measured-value 0x1234 3
    chip-tool relativehumiditymeasurement read measured-value 0x1234 4

## 12) HIL (Hardware-in-Loop)
- ESP32 programming header (3V3/GND/TX/RX/GPIO0).
- UART log STM32↔ESP32 at 115200 bps; keep `.uartlog` files for regression tests.
- HIL suite executes all steps from 11) on the real purifier; attach results to the PR as “Artifacts”.

## 13) OTA — minimal guide (Requestor)
- Enable the OTA Requestor role in config.
- For tests: run an OTA Provider on Linux; set a new version + signed `app.bin`; verify Requestor → Provider → Apply → Reboot flow.
- Policy: OTA is not gated on a synchronized clock (owner decision, 2026-12-09); signature and version checks apply as before. On the bench, do not start OTA when the test bench UPS is low (if applicable).

## 14) Security & safety
- STM32 remains the authority for faults (door open, over-temp, motor stall, missing filter). Do **not** bypass interlocks; propagate state via `OperationalState`.
- Debounce + rate-limit UART writes (mode/level), max 2 cmds/s.
- Do not expose credentials in repo/artifacts; use standard commissioning and a secret store for OTA signing keys.

## 15) Definition of Done (per milestone)
- Green CI (lint + unit tests).
- chip-tool demo for targeted clusters.
- HIL log attached for features touching STM32.
- Docs updated (README + MIOT_PROTOCOL + CHANGELOG).

## 16) Versioning & release
- SemVer: MAJOR.MINOR.PATCH.
- Tag `vX.Y.Z` triggers the release pipeline (`.github/workflows/release.yml`): it builds,
  signs and verifies the ESP32 image and attaches the app and OTA images, bootloader,
  partition table, `ota_data_initial.bin`, `verification.json`, source hashes, the MCU
  signing public key and coverage reports. Without the signing secret it fails closed.

---
## Annex (MIoT 3H mapping summary)
| Function | MIoT (SIID/PIID) | Matter |
|---|---|---|
| Power | 2/2 | OnOff.OnOff |
| Mode | 2/5 (0/1/2) | ModeSelect.CurrentMode |
| Favorite level | 10/10 (0..14) | FanControl.SpeedSetting / PercentSetting |
| Motor RPM | 10/8 | (vendor RO) / FanControl read-only |
| PM2.5 (µg/m³) | 3/6 | PM2_5 Concentration Measurement |
| Temp (°C) | 3/8 | Temperature Measurement |
| RH (%) | 3/7 | Relative Humidity Measurement |
| Child Lock | 7/1 | Vendor ChildLock / OperationalState signal |
| Display Brightness | 6/1 | Vendor enum |
| Filter Life % | 4/3 | Vendor + OperationalState(Service) |
| Filter Hours | 4/5 | Vendor |
| Total Volume | 13/1 | Vendor counter |
