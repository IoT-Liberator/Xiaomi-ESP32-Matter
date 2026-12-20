# MJSTG1 Matter controls and MIoT mapping

## Coverage by interface

The [FULL firmware](../README.md#product-selection) exposes one Robotic
Vacuum Cleaner endpoint. The table distinguishes standard Matter controls
from the project-specific administrator command and Xiaomi's MIoT interface.

| Capability | Standard Matter | Other device interface |
| --- | --- | --- |
| Cleaning route and start | RVC Run Mode `SupportedModes`, `CurrentMode`, `ChangeToMode` | MIoT setting 2.p4 followed by action 2.a1 |
| Suction and mop presence | RVC Clean Mode `SupportedModes`, `CurrentMode`, `ChangeToMode`. Mop presence changes the mode tags. | 2.p6 suction, 16.p1 mop present |
| State and control | RVC Operational State, `Pause`, `Resume` and `GoHome` | 2.p1, 3.p2 and the [operational commands](#operational-commands) |
| Errors and completed tasks | `OperationalError`, `OperationCompletion` with elapsed and paused seconds and the last error | 2.p2 supplies the fault code |
| Locate by sound | Identify | 6.a1 |
| Battery and charging | Power Source | 3.p1 and 3.p2 |
| Water level, alarm, volume, language, Do Not Disturb, direction | No Matter controls | [MIoT properties](MIOT_RPC.md#what-the-mcu-supplies) |
| Filter and brush life, resets, cleaning totals | No Matter attributes or commands | MIoT services 9, 11, 14 and 15 |
| Device LAN access | Project-specific extension only | [Matter administrator command](../../docs/MIIO_LAN_TOKEN_MATTER.md) |
| ESP32 updates | OTA Requestor | [Authenticated LAN update](RVC_OTA.md) |
| Rooms, maps and saved cleaning history | No Service Area cluster, room selector or history | The adapter validates incoming event shapes and keeps map points, cleaning records and log strings out of the public interface. |

The robot provides no countdown estimate or operational phases. Individual
controllers can expose a subset of the firmware's controls in their UI.
The [registration code](../main/matter_rvc.cpp), [planner](../main/rvc_model.c)
and [host tests](../tests/test_rvc_model.c) define these behaviors.

## Endpoint

| Endpoint | Device type | Main clusters |
| --- | --- | --- |
| 0 | Root Node | Basic Information, commissioning, access control, OTA Requestor on OTA builds |
| 1 | Robotic Vacuum Cleaner (`0x0074`) | Identify, RVC Run Mode (`0x0054`), RVC Clean Mode (`0x0055`), RVC Operational State (`0x0061`), Power Source (Battery and Rechargeable), vendor cluster `0xFFF2FC00` on broker builds |

## Operational state

| 2.1 status | 3.2 charging | OperationalState |
|---|---|---|
| 1 Idle | 0 / unknown | Stopped |
| 1 Idle | 1 | Charging |
| 1 Idle | 2 | Docked |
| 2 Sweeping | – | Running |
| 3 Paused | – | Paused |
| 4 Error | – | Error (ErrorStateID from 2.2) |
| 5 Charging | 1 | Charging |
| 5 Charging | 0, 2 or unknown | Docked |
| 6 Go Charging | – | SeekingCharger |

## Errors

| 2.2 | Fault | ErrorStateID |
|---|---|---|
| 1, 2 | left / right wheel | WheelsJammed 0x4C |
| 3 | cliff sensor | NavigationSensorObscured 0x4E |
| 4 | low battery | LowBattery 0x48 |
| 5, 12 | bumper / robot lifted | Stuck 0x41 |
| 6, 7 | main / side brush | BrushJammed 0x4D |
| 8 | fan motor | UnableToCompleteOperation 0x02 |
| 9 | 2-in-1 tank missing | DustBinMissing 0x42 |
| 10 | charging fault | UnableToCompleteOperation 0x02 |
| 11 | water low | WaterTankEmpty 0x44 |
| 0 while 2.1 = 4, or unknown | | UnableToCompleteOperation 0x02 |

OperationalError is emitted on entry into Error and when the MIoT cause changes while in Error.
The standard ID carries the category. ErrorStateDetails carries the cause, including the
wheel side when known. A missing cause or zero fault while in Error returns GenericFailure
on Start until a cause or a different state arrives. Repeated polls of the same fault are silent.
The charging fault alone does not establish that the robot failed to find its dock.

## Run modes (no DirectModeChange)

Use the mode value in `ChangeToMode`. To stop cleaning, select Idle.
The robot has no separate Operational State Stop command.

| Value | Label | Tags | MIoT |
|---|---|---|---|
| 0 | Auto clean | Cleaning, Auto | SET 2.4 = 1, ACTION 2.1 |
| 1 | Edge clean | Cleaning | SET 2.4 = 3, ACTION 2.1 |
| 2 | Idle | Idle | ACTION 2.2 (13.2 while going home) |
| 3 | Spot clean | Cleaning | SET 2.4 = 2, ACTION 2.1 |

Changing to a different cleaning mode while working returns InvalidInMode.
Use the Operational State Resume command to leave Paused. The SDK treats
a request for the already selected mode as a successful no-op. A start
while 2.1 = 4 is refused with the status of the fault (Stuck, BatteryLow,
DustBinMissing, WaterTankEmpty, or GenericFailure).

A mode SET must succeed before Start is queued. A refused or expired SET
ends the request. ChangeToMode reports local queue admission. The SDK
immediately selects the accepted mode. The robot retains that selection
while SET or Start is outstanding and, after a successful Start, until
a fresh 2.1 report or read. This lets a subsequent change to Idle reach
the delegate even when the last observed state is still Idle. A Stop
withdraws a queued request. After Start has gone out, Stop is forwarded
once if the queue accepts it.

OperationalState and task timing follow the MCU. A task opens when the
robot sweeps, keeps its mode through Paused and SeekingCharger, and closes
at Stopped, Charging or Docked with an OperationCompletion event (total
and paused seconds and the last error). Pause while running requests
action 2.a2. The resulting status distinguishes Paused from Stopped.

## Clean modes

A controller can present a single Vacuum option while the mop is absent.
All four suction levels share that tag. The separate Run Mode selector
controls the cleaning route through 2.4. A Vacuum label alone does not
identify the requested Run Mode.

The Clean Mode values match the suction setting (2.p6). The four levels
are 0 Quiet, 1 Standard (Auto tag), 2 Medium and 3 Max. Each carries the
Vacuum tag and gains the Mop tag when the module is fitted (16.p1). The
firmware reports the changed list. A suction change while Running or Paused
returns `CleaningInProgress`. Water level (2.p5) is available through MIoT.

## Operational commands

| Command | Allowed in | MIoT |
|---|---|---|
| Pause | Running, SeekingCharger | ACTION 2.2 / ACTION 13.2 |
| Resume | Paused | ACTION 2.1 |
| GoHome | All except Charging and Docked | ACTION 13.1 |
| Identify | any | ACTION 6.1 |

Invalid operational commands return CommandInvalidInState. A refused
queue admission returns UnableToCompleteOperation. Identify uses a
separate SDK callback. The SDK discards its local error, so a response
to Identify cannot confirm that 6.1 was queued.

## Power Source

| Attribute | From |
|---|---|
| BatPercentRemaining | 3.1 × 2 |
| BatChargeLevel | ≤ 10 % Critical, ≤ 20 % Warning, else OK |
| BatChargeState | 3.2: 0 IsNotCharging, 1 IsCharging, 2 IsAtFullCharge |
| BatReplaceability | FactoryReplaceable |

## Polling

The first poll and every sixth poll after it read route, water and
suction (2.p4–6). All other polls read status, fault, battery, charging
and mop presence (2.p1, 2.p2, 3.p1, 3.p2 and 16.p1). The interval is
two seconds while Running, Paused, SeekingCharger or in Error, and ten
seconds at rest. A queued Matter command with MCU work enables the
two-second interval for 20 seconds. The UART layer rejects values outside
the [MIoT profile](../main/rvc_spec.c).
