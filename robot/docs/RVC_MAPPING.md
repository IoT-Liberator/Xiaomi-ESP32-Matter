# mijia.vacuum.v2 ↔ Matter RVC

The rules of `robot/main/rvc_model.c`, held by `robot/tests/test_rvc_model.c`. Sources: the
published MIoT spec `urn:miot-spec-v2:device:vacuum:0000A006:mijia-v2:1`
(home.miot-spec.com/spec/mijia.vacuum.v2), the community documentation of firmware 2.0.8.6146
(python-miio's G1 vacuum integration, dustcloud), and the Matter 1.4 Application Cluster
specification (RVC Run Mode 0x0054, RVC Clean Mode 0x0055, RVC Operational State 0x0061).

## Endpoint

| Endpoint | Device type | Clusters |
|---|---|---|
| 0 | Root Node | the defaults of esp-matter |
| 1 | Robotic Vacuum Cleaner (0x0074) | Identify, RVC Run Mode, RVC Clean Mode, RVC Operational State (Pause, Resume, GoHome, OperationCompletion), Power Source (Battery, Rechargeable) |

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
| 5 Charging | 0, 2 | Docked |
| 6 Go Charging | – | SeekingCharger |

## Errors (2.2 → ErrorStateID)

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

Registered alphabetically, the value being the index: Apple Home sorts the list and selects by
position.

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
and paused seconds and the last error). A single 2.2 while running is
modeled as Pause. During the [assembled trial](../README.md#assembled-robot)
the owner observed motion stop on Pause. Xiaomi Home reported 2.1 changing
from 2 to 3, then back to 2 on resumption. No simultaneous UART trace was
available to identify the individual action frames.

## Clean modes

A controller can present a single Vacuum option while the mop is absent.
All four suction levels share that tag. The separate Run Mode selector
controls the cleaning route through 2.4. A Vacuum label alone does not
identify the requested Run Mode.

The suction level 2.6, values as on the wire: 0 Quiet, 1 Standard (Auto tag), 2 Medium, 3 Max,
each tagged Vacuum, and also Mop while the mop module is in (16.1); the change of the list is
reported. A change while Running or Paused is refused with CleaningInProgress until a capture
shows that the MCU takes 2.6 while it sweeps.

Not yet mapped: the water level 2.5 (1..3), which only matters with the mop.

## Operational commands

| Command | Allowed in | MIoT |
|---|---|---|
| Pause | Running, SeekingCharger | ACTION 2.2 / ACTION 13.2 |
| Resume | Paused | ACTION 2.1 |
| GoHome | not Charging, Docked | ACTION 13.1 (2.3 answers -4003 on 2.0.8) |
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

The state batch {2.1, 2.2, 3.1, 3.2, 16.1} every 2 s while the robot moves (and for 20 s after
any command), every 10 s at rest; the settings {2.4, 2.5, 2.6} every sixth poll and first.
Values outside the spec's ranges are refused by the MIIO engine.

## Later

Matter mapping for consumables, water level and service areas depends on
physical observations. The [MIoT adapter](MIOT_RPC.md) already exposes
consumable counters and water level independently of the Matter clusters.
