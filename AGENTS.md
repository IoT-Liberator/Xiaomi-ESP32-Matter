# Xiaomi ESP32 Matter contributor guide

## Project and scope

The ESP32 applications implement Matter over Wi-Fi, Bluetooth commissioning, Xiaomi integration and signed updates for [five purifier profiles and MJSTG1](docs/PRODUCTS.md). Preserve the appliance controller's authority over sensors, motors and interlocks. Controller firmware is maintained in [Xiaomi STM32 Embassy](https://github.com/IoT-Liberator/Xiaomi-STM32-Embassy). MJSTG1 uses its original Amicro controller.

Use the [Matter feature guide](docs/MATTER_FEATURES.md) for the endpoint and cluster inventory, per-model differences and functions without a Matter mapping. The [UART reference](docs/MIOT_PROTOCOL.md) and [robot mapping](robot/docs/RVC_MAPPING.md) explain the two control paths.

## Development

- The applications share [main/app_main.c](main/app_main.c) and select the appropriate [product profile](tools/product_catalog.py). The robot has a separate [build entry point](robot/README.md).
- Follow the [developer guide](docs/DEVELOPER_GUIDE.md) and [build instructions](docs/BUILDING.md). Use the exact ESP-IDF, ESP-Matter and connectedhomeip revisions from [sdk-versions.json](sdk-versions.json).
- Keep [host tests and simulation](docs/VALIDATION.md) distinct from [physical validation](docs/HIL_TESTING.md). Match the model, build profile and software version when recording a result. Test changes to the UART through readback and cover rate limiting and write coalescing.
- The [build workflow](.github/workflows/build.yml) describes development checks. The [release workflow](.github/workflows/release.yml) packages signed firmware on version tags. See the [version policy](docs/OTA.md#release-version-policy) and [security notes](docs/SECURITY_NOTES.md).

## Conventions & quality gates
- **Code style**: clang-format (LLVM style, 100 cols). Runs in CI (`tools/lint.sh`).
- **Conventional Commits**: `feat:`, `fix:`, `build:`, `docs:`, `test:`, `refactor:`, `ci:`.
- **Mandatory reviews**: min 1 reviewer; changes in `main/miot_*` or `matter_*` require 2 reviewers.
- **Coverage**: host tests (MIoT parser, AQI conversions) ≥ 80% lines per module.
- **Security**: no hardcoded secrets; provisioning via standard commissioning; signed OTA.

## Pull requests

Use the [pull request template](.github/PULL_REQUEST_TEMPLATE.md). Keep changes small. Each milestone should ship through one or more pull requests. A pull request adding two or more new clusters must include tests. Describe affected models, implementation, docs, tests, build results and any effect on commissioning, UART, storage or OTA. Include relevant chip-tool checks and redacted HIL results where applicable.
