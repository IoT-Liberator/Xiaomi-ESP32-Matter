# 3H UART sources and property meanings

The 3H profile combines the [stock ESP32 reference](STOCK_UART_CONTRACT.md),
community implementations and the published model schema. The [current
transport](MIOT_PROTOCOL.md) and [Matter feature list](MATTER_FEATURES.md)
describe what this firmware exposes. Published MIoT properties span the
appliance and gateway, so the schema alone cannot assign ownership to a
specific MCU.

## Source snapshots

| Source | Pinned revision | Role |
|---|---|---|
| [jaromeyer/mipurifier-esphome](https://github.com/jaromeyer/mipurifier-esphome/tree/b319976282e794e2378f57ed013efb6e7c3bd75f) | `b319976282e794e2378f57ed013efb6e7c3bd75f` | Earlier 3H-focused implementation and author's handwritten notes |
| [dhewg/esphome-miot](https://github.com/dhewg/esphome-miot/tree/adbd3bf948447651d66a82eab0807ea192ca858d) | `adbd3bf948447651d66a82eab0807ea192ca858d` | General MIoT transport and explicit mb3 device configuration |
| [Serial protocol translation](https://github.com/blakadder/miot/blob/d4118e1ab6f2a7b23f0f613a6f5a3019ef1289c3/README.md) | `d4118e1ab6f2a7b23f0f613a6f5a3019ef1289c3` | Generic framing, polling, identity, version requests and deadlines |
| [Published mb3 v3 schema](https://miot-spec.org/miot-spec-v2/instance?type=urn:miot-spec-v2:device:air-purifier:0000A007:zhimi-mb3:3) | [Local profile](MB3_MIOT_RESEARCH_PROFILE.json) | 57 properties, three actions and four events, with the version in which each appeared |

## Transport

The [3H configuration](https://github.com/dhewg/esphome-miot/blob/adbd3bf948447651d66a82eab0807ea192ca858d/config/zhimi.airpurifier.mb3.yaml#L54-L62)
uses TX17, RX16 and 115200 baud. The [line dispatcher](https://github.com/dhewg/esphome-miot/blob/adbd3bf948447651d66a82eab0807ea192ca858d/components/miot/miot.cpp#L243-L247)
and [handwritten protocol notes](https://github.com/jaromeyer/mipurifier-esphome/blob/b319976282e794e2378f57ed013efb6e7c3bd75f/protocol.pdf)
corroborate CR-terminated ASCII, `get_down` polling, `down set_properties`
and inbound `properties_changed` and `result` messages.

The serial reference describes a 512-byte message limit, 64 arguments and
a four-second RPC deadline. The 3H stock image also schedules reboot after
four seconds. This is separate from the RPC deadline and differs from the
generic reference's half-second delay.

Both [the earlier implementation](https://github.com/jaromeyer/mipurifier-esphome/blob/b319976282e794e2378f57ed013efb6e7c3bd75f/mipurifier.h#L194-L209)
and [the later scheduler](https://github.com/dhewg/esphome-miot/blob/adbd3bf948447651d66a82eab0807ea192ca858d/components/miot/miot.cpp#L83-L86)
write `13:9=60` at 60-second intervals. The schema calls this property
`aqi-updata-heartbeat` and defines a range of 0–65534. It specifies no
whole-controller reset behavior. The firmware limits this compatibility
write to the 3H.

## Typed model profile and version boundaries

The [local profile](MB3_MIOT_RESEARCH_PROFILE.json) preserves schema types,
access and enumerations. Version 1 has 55 properties. Version 2 adds
`15:12` (temperature unit) and `15:13` (serial number). Version 3 has
the same property set. The [runtime mapping](../main/miot_map_3h.c)
selects the values the ESP32 uses.

| IDs | Schema meaning | 3H interpretation |
| --- | --- | --- |
| `2:1` | Fault code 0–5 | The raw labels for faults 4 and 5 are `error_hum` and `error_temp`. |
| `2:2` | Boolean power | Sent as `true` or `false`. |
| `2:4`, `2:5` | Level 1–3, mode 0–3 | Mode 3 selects manual presets. `2:4` selects the level. |
| `3:6`, `3:7`, `3:8` | PM2.5, relative humidity, temperature | µg/m³, %, °C before Matter conversion. |
| `4:3`, `4:5`, `12:1` | Remaining filter life, filter hours, use time | Percent, hours and seconds respectively. |
| `6:1` | Panel brightness | 0 bright, 1 dim, 2 off. |
| `10:7`, `10:10` | Motor Favorite target 300–2300, Favorite level 0–14 | Matter fan speed uses mode 2 and the zero-based `10:10` index. |
| `10:8`, `10:9` | Motor speed and target readback | Compare measured RPM and the requested target separately. |
| `13:5`, `13:7`, `13:9` | AQI state, sampling state, heartbeat | Only `13:9` carries the compatibility write. |
| `15:5`, `15:6` | Filter door, reboot cause | Reboot categories are hardware, software, update and watchdog. |
| `15:8`, `15:9` | Hardware version, I²C error count | Diagnostic properties. |
| `15:10` | Read-only manual level | The ESP32 preset control writes `2:4`. |

The [ESPHome fan implementation](https://github.com/dhewg/esphome-miot/blob/adbd3bf948447651d66a82eab0807ea192ca858d/components/miot/fan/miot_fan.cpp#L137-L144)
uses the motor Favorite path. Its values cannot be copied directly into
Matter's speed index. The [ESPHome YAML](https://github.com/dhewg/esphome-miot/blob/adbd3bf948447651d66a82eab0807ea192ca858d/config/zhimi.airpurifier.mb3.yaml)
also presents a selector for `15:10` and sends arguments for filter reset
`4:1`. The published schema marks that property read-only and lists no input
arguments for the action. The 3H Matter endpoint exposes filter condition
and warnings without a filter-reset command.

## Events and front-panel behavior

The published events are child-lock trigger `8:1`, filter end of life
`9:1`, filter door opened `9:2` and status report `15:1` carrying property 1.
The first three have no arguments. A single ID pair can have three meanings.
Property `8:1` is a read-only button string, event `8:1` indicates a child-lock
trigger and action `8:1` toggles power. Action `8:2` toggles mode. The event
list describes the schema. Actual emission depends on the controller.

## Community reports

[3H field reports](https://github.com/jaromeyer/mipurifier-esphome/issues/10)
and [mb3 configuration feedback](https://github.com/dhewg/esphome-miot/pull/20#issuecomment-2081167227)
describe ESPHome installations. [Clock behavior](https://github.com/dhewg/esphome-miot/issues/18)
and [board revision differences](https://github.com/dhewg/esphome-miot/issues/104)
provide additional hardware context. For this project's evidence and test
scope see [validation](VALIDATION.md).

## Source licensing metadata

The pinned jaromeyer repository uses the Unlicense. The pinned dhewg
repository uses GPLv3 for C/C++ runtime files and MIT for Python and other
portions. This Apache-2.0 project records protocol observations and links
to those sources. The runtime implementation is independent.
