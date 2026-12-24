#pragma once
#include "purifier_automation.h"
#include <cstdint>
/* Development vendor schema: IDs are a wire contract; keep values stable. */
namespace vendor_contract {
inline constexpr uint32_t Cluster = 0xfff2fc00;
namespace Attribute {
inline constexpr uint32_t ChildLock = 0;
inline constexpr uint32_t DisplayBrightness = 1;
inline constexpr uint32_t FilterLife = 2;
inline constexpr uint32_t FilterHours = 3;
inline constexpr uint32_t MotorRPM = 4;
inline constexpr uint32_t Fault = 5;
inline constexpr uint32_t TelemetryValid = 6;
inline constexpr uint32_t EstimateValid = 7;
inline constexpr uint32_t FullRPM = 8;
inline constexpr uint32_t FullPower = 9;
inline constexpr uint32_t StandbyPower = 10;
inline constexpr uint32_t NoiseIndex = 11;
inline constexpr uint32_t Estimated = 12;
inline constexpr uint32_t ExternalPM = 13;
inline constexpr uint32_t ExternalAuto = 14;
inline constexpr uint32_t PowerValid = 15;
inline constexpr uint32_t Schedule0 = 16;
inline constexpr uint32_t Schedule1 = 17;
inline constexpr uint32_t Schedule2 = 18;
inline constexpr uint32_t Schedule3 = 19;
inline constexpr uint32_t MeanPM = 20;
inline constexpr uint32_t PeakPM = 21;
inline constexpr uint32_t AirPolicy = 22;
inline constexpr uint32_t EnergyCoveredMs = 23;
inline constexpr uint32_t AutomationState = 24;
inline constexpr uint32_t Buzzer = 25;
inline constexpr uint32_t TransportState = 26;
inline constexpr uint32_t TransportFault = 27;
inline constexpr uint32_t ExpiredRequests = 28;
inline constexpr uint32_t RejectedRequests = 29;
inline constexpr uint32_t RxErrors = 30;
inline constexpr uint32_t Recoveries = 31;
inline constexpr uint32_t MalformedLines = 32;
inline constexpr uint32_t ReadbackAgeMs = 33;
inline constexpr uint32_t DeniedLifecycle = 34;
inline constexpr uint32_t LifecycleResult = 35;
/* Auto curve profiles (docs/AUTO_CURVE.md), only where the MCU runs this project's firmware, absent
 * in safe mode. */
inline constexpr uint32_t CurveDesired = 36;
inline constexpr uint32_t CurveApplied = 37;
inline constexpr uint32_t CurvePending = 38;
inline constexpr uint32_t CurveError = 39;
inline constexpr uint32_t ContextRule0 = 40; /* to 43, write needs Manage */
/* What the MCU says of itself and of its particle sensor over service 91. Empty while unknown. */
inline constexpr uint32_t SensorSerial = 44; /* 91:13, 20 hex digits */
inline constexpr uint32_t McuVersion = 45;   /* 91:5 */
inline constexpr uint32_t SensorType = 46;   /* 91:14, "H42", "H43" or "H44" */
inline constexpr uint32_t SensorFan = 47;    /* 91:12, the sensor's own units */
inline constexpr uint32_t TargetRPM = 48;    /* null where the MCU has none */
inline constexpr uint32_t FilterDays = 49;   /* null where the MCU has none */
inline constexpr uint32_t Ionizer = 50;      /* plasma on Elite; null where the unit has none */
} // namespace Attribute
namespace Command {
inline constexpr uint32_t Commission = 0, Restart = 1, ArmReset = 2, FactoryReset = 3,
                          ConfirmPeerReset = 4, ArmLanToken = 5, ReadLanToken = 6;
/* Generated: the answer to ReadLanToken, field 0 the 16-byte LAN token. */
inline constexpr uint32_t LanTokenResponse = 7;
} // namespace Command
enum class Lifecycle : uint8_t { None = 0, Pending = 1, Completed = 2, Failed = 3 };
using Automation = PurifierAutomation::State;
inline constexpr uint32_t DiagnosticAttributes[] = {
    Attribute::TransportState,   Attribute::TransportFault, Attribute::ExpiredRequests,
    Attribute::RejectedRequests, Attribute::RxErrors,       Attribute::Recoveries,
    Attribute::MalformedLines,   Attribute::ReadbackAgeMs,  Attribute::DeniedLifecycle};
} // namespace vendor_contract
