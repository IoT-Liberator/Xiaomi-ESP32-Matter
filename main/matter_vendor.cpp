#include "matter_vendor.h"
#include "vendor_contract.h"
using namespace esp_matter;
bool matter_vendor_init(endpoint_t *ep, const purifier_settings::State &settings) {
  auto *vendor = cluster::create(ep, vendor_contract::Cluster, CLUSTER_FLAG_SERVER);
  if (!vendor)
    return false;
  cluster::global::attribute::create_feature_map(vendor, 0);
  cluster::global::attribute::create_cluster_revision(vendor, 1);
  if (!attribute::create(vendor, vendor_contract::Attribute::ChildLock, ATTRIBUTE_FLAG_WRITABLE,
                         esp_matter_bool(false)) ||
      !attribute::create(vendor, vendor_contract::Attribute::DisplayBrightness,
                         ATTRIBUTE_FLAG_WRITABLE, esp_matter_uint8(0)) ||
      !attribute::create(vendor, vendor_contract::Attribute::FilterLife, ATTRIBUTE_FLAG_NULLABLE,
                         esp_matter_nullable_uint8(nullable<uint8_t>())) ||
      !attribute::create(vendor, vendor_contract::Attribute::FilterHours, ATTRIBUTE_FLAG_NULLABLE,
                         esp_matter_nullable_uint32(nullable<uint32_t>())) ||
      !attribute::create(vendor, vendor_contract::Attribute::MotorRPM, ATTRIBUTE_FLAG_NULLABLE,
                         esp_matter_nullable_uint16(nullable<uint16_t>())) ||
      !attribute::create(vendor, vendor_contract::Attribute::Fault, ATTRIBUTE_FLAG_NULLABLE,
                         esp_matter_nullable_uint8(nullable<uint8_t>())) ||
      !attribute::create(vendor, vendor_contract::Attribute::TelemetryValid, ATTRIBUTE_FLAG_NONE,
                         esp_matter_bool(false)) ||
      !attribute::create(vendor, vendor_contract::Attribute::EstimateValid, ATTRIBUTE_FLAG_NONE,
                         esp_matter_bool(false)))
    return false;
  auto *v = vendor;
  if (!attribute::create(v, vendor_contract::Attribute::FullRPM, ATTRIBUTE_FLAG_WRITABLE,
                         esp_matter_uint16(settings.calibration.full_rpm)) ||
      !attribute::create(v, vendor_contract::Attribute::FullPower, ATTRIBUTE_FLAG_WRITABLE,
                         esp_matter_uint32(settings.calibration.full_power_mw)) ||
      !attribute::create(v, vendor_contract::Attribute::StandbyPower, ATTRIBUTE_FLAG_WRITABLE,
                         esp_matter_uint32(settings.calibration.standby_power_mw)) ||
      !attribute::create(v, vendor_contract::Attribute::NoiseIndex, ATTRIBUTE_FLAG_NULLABLE,
                         esp_matter_nullable_uint8(nullable<uint8_t>())) ||
      !attribute::create(v, vendor_contract::Attribute::Estimated, ATTRIBUTE_FLAG_NONE,
                         esp_matter_bool(true)) ||
      !attribute::create(v, vendor_contract::Attribute::ExternalPM, ATTRIBUTE_FLAG_NULLABLE,
                         esp_matter_nullable_float(nullable<float>())) ||
      !attribute::create(v, vendor_contract::Attribute::ExternalAuto, ATTRIBUTE_FLAG_NONE,
                         esp_matter_bool(false)) ||
      !attribute::create(v, vendor_contract::Attribute::PowerValid, ATTRIBUTE_FLAG_NONE,
                         esp_matter_bool(false)) ||
      !attribute::create(v, vendor_contract::Attribute::MeanPM, ATTRIBUTE_FLAG_NULLABLE,
                         esp_matter_nullable_float(nullable<float>())) ||
      !attribute::create(v, vendor_contract::Attribute::PeakPM, ATTRIBUTE_FLAG_NULLABLE,
                         esp_matter_nullable_float(nullable<float>())) ||
      !attribute::create(v, vendor_contract::Attribute::AirPolicy, ATTRIBUTE_FLAG_WRITABLE,
                         esp_matter_uint8(settings.air_policy)) ||
      !attribute::create(v, vendor_contract::Attribute::EnergyCoveredMs, ATTRIBUTE_FLAG_NONE,
                         esp_matter_uint64(0)) ||
      !attribute::create(v, vendor_contract::Attribute::AutomationState, ATTRIBUTE_FLAG_NONE,
                         esp_matter_uint8(0)))
    return false;
  for (unsigned i = 0; i < 4; ++i) {
    if (!attribute::create(v, vendor_contract::Attribute::Schedule0 + i, ATTRIBUTE_FLAG_WRITABLE,
                           esp_matter_uint32(settings.rules[i])))
      return false;
  }
  if (!attribute::create(v, vendor_contract::Attribute::Buzzer,
                         ATTRIBUTE_FLAG_WRITABLE | ATTRIBUTE_FLAG_NULLABLE,
                         esp_matter_nullable_bool(nullable<bool>())))
    return false;
  for (uint32_t id = vendor_contract::Attribute::TransportState;
       id <= vendor_contract::Attribute::DeniedLifecycle; ++id)
    if (!attribute::create(v, id, ATTRIBUTE_FLAG_NONE, esp_matter_uint32(0)))
      return false;
  static char empty[] = "";
  return attribute::create(v, vendor_contract::Attribute::LifecycleResult, ATTRIBUTE_FLAG_NONE,
                           esp_matter_uint8(0)) &&
         attribute::create(v, vendor_contract::Attribute::SensorSerial, ATTRIBUTE_FLAG_NONE,
                           esp_matter_char_str(empty, 0), 20) &&
         attribute::create(v, vendor_contract::Attribute::McuVersion, ATTRIBUTE_FLAG_NONE,
                           esp_matter_char_str(empty, 0), 23) &&
         attribute::create(v, vendor_contract::Attribute::SensorType, ATTRIBUTE_FLAG_NONE,
                           esp_matter_char_str(empty, 0), 3) &&
         attribute::create(v, vendor_contract::Attribute::SensorFan, ATTRIBUTE_FLAG_NULLABLE,
                           esp_matter_nullable_uint16(nullable<uint16_t>())) &&
         attribute::create(v, vendor_contract::Attribute::TargetRPM, ATTRIBUTE_FLAG_NULLABLE,
                           esp_matter_nullable_uint16(nullable<uint16_t>())) &&
         attribute::create(v, vendor_contract::Attribute::FilterDays, ATTRIBUTE_FLAG_NULLABLE,
                           esp_matter_nullable_uint16(nullable<uint16_t>())) &&
         attribute::create(v, vendor_contract::Attribute::Ionizer,
                           ATTRIBUTE_FLAG_WRITABLE | ATTRIBUTE_FLAG_NULLABLE,
                           esp_matter_nullable_bool(nullable<bool>()));
}
