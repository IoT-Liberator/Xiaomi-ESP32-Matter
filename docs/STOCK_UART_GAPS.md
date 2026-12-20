# 3H UART compatibility limits

The ESP32 can operate a Mi Air Purifier 3H with either the original v17
controller or the [project STM32 firmware](MCU_UPDATE.md). The controller
continues to own the motor, sensors and interlocks. Changing the ESP32
firmware alone leaves that controller in place.

## What the installed controller changes

| Feature | Stock 3H v17 | Project 3H MCU 0.9.1 |
| --- | --- | --- |
| Power, modes, speed, panel settings and ordinary measurements | Standard MIIO | Standard MIIO |
| Pairing display and timed Identify through service 91 | Unavailable | Available after the capability probe |
| PM1.0 and PM10 | No extension readings | Depend on a compatible particle sensor and a fresh sample |
| Extended fault mask and running MCU image information | Unavailable | Readable through service 91 |
| Curve state and conditional writes | Unavailable | Curve state is readable. Production curve control is inactive. |
| Panel commissioning | Both stock two-button holds send `restore`, which resets the ESP32 | A separate panel event can request a commissioning window. `restore` still means factory reset. |

The [service 91 reference](MIIO_EXTENSIONS.md) lists the capabilities
advertised by each controller. A negative probe leaves the standard
protocol available. See [Matter features](MATTER_FEATURES.md) for what a
controller app can read or change.

## How to interpret a reading or command

- **Power and speed.** A SET acknowledgement can update a cached setpoint.
  Motor RPM comes from `10:8`. Compare the next sample with the requested
  level when checking physical response.
- **Measurements.** A missing or expired sensor value is unavailable. The
  ESP32 cannot turn it into a valid zero. Power and energy use estimates.
  The relative noise index has no acoustic calibration.
- **Filter and events.** Matter exposes filter condition and warnings
  without a filter-reset command. The stock event namespace has no generic
  Matter relay. A property and an event can share the same numeric IDs.
- **Timing.** The 4 s transaction budget, the 60 s AQI compatibility write
  and the deferred reboot timer have separate purposes. The UART has no
  transaction ID. An exceptionally late reply can match a newer request
  for identical IDs after the [hold interval](MIOT_PROTOCOL.md#timeouts-and-link-recovery).
- **Display.** The legacy `cloud` icon can indicate that the ESP32 has a
  network connection and a Matter fabric. Xiaomi Cloud enrollment is
  independent.
- **Firmware.** [ESP32 OTA](OTA.md) and a [3H MCU update](MCU_UPDATE.md)
  target different processors. An MCU update requires a 3H build with
  the sender enabled.

## Scope of the evidence

The [original UART reference](STOCK_UART_CONTRACT.md) describes the 3H
stock ESP32 application. [Community sources](EXTERNAL_UART_RESEARCH.md)
corroborate the line grammar and document schema differences. Neither
establishes hardware behavior for a different [product profile](PRODUCTS.md).

Use [hardware checks](HIL_TESTING.md) to assess panel timing, BLE and
controller behavior, electrical reset coupling, sensor accuracy and
motor response for a particular firmware and board.
