#pragma once

#include "binding_sources.h"
#include <app/ReadClient.h>
#include <array>
#include <clusters/BasicInformation/AttributeIds.h>
#include <clusters/BridgedDeviceBasicInformation/AttributeIds.h>
#include <clusters/Pm25ConcentrationMeasurement/Enums.h>
#include <clusters/PowerSource/Enums.h>

namespace binding_sources {
using namespace chip;
using namespace chip::app;
using namespace chip::app::Clusters;

constexpr auto clusters = [] {
  std::array<ClusterId, Count> ids{};
  ids[PM25] = Pm25ConcentrationMeasurement::Id;
  ids[PM1] = Pm1ConcentrationMeasurement::Id;
  ids[PM10] = Pm10ConcentrationMeasurement::Id;
  ids[TVOC] = TotalVolatileOrganicCompoundsConcentrationMeasurement::Id;
  ids[Temperature] = TemperatureMeasurement::Id;
  ids[Humidity] = RelativeHumidityMeasurement::Id;
  return ids;
}();
constexpr AttributeId measured = Pm25ConcentrationMeasurement::Attributes::MeasuredValue::Id;
constexpr AttributeId unit = Pm25ConcentrationMeasurement::Attributes::MeasurementUnit::Id;
constexpr AttributeId power_features = PowerSource::Attributes::FeatureMap::Id;
constexpr AttributeId icd_mode = IcdManagement::Attributes::OperatingMode::Id;
constexpr AttributeId root_label = BasicInformation::Attributes::NodeLabel::Id;
constexpr AttributeId endpoint_label = BridgedDeviceBasicInformation::Attributes::NodeLabel::Id;
using Unit = Pm25ConcentrationMeasurement::MeasurementUnitEnum;

inline unsigned channel(ClusterId cluster) {
  for (unsigned i = 0; i < Count; ++i)
    if (cluster == clusters[i])
      return i;
  return Count;
}

struct Paths {
  static constexpr size_t measurements = Count, units = pollutant_count;
  static constexpr size_t labels = 2, power_sources = 2, icd_modes = 1;
  AttributePathParams list[measurements + units + labels + power_sources + icd_modes];
  size_t count = 0;
  explicit Paths(const Target &target) {
    auto ep = target.key.endpoint;
    for (unsigned i = 0; i < Count; ++i) {
      if (!(target.channels & bit(i)))
        continue;
      list[count++] = AttributePathParams(ep, clusters[i], measured);
      if (pollutants & bit(i))
        list[count++] = AttributePathParams(ep, clusters[i], unit);
    }
    list[count++] = AttributePathParams(0, BasicInformation::Id, root_label);
    list[count++] = AttributePathParams(ep, BridgedDeviceBasicInformation::Id, endpoint_label);
    list[count++] = AttributePathParams(0, IcdManagement::Id, icd_mode);
    list[count++] = AttributePathParams(0, PowerSource::Id, power_features);
    if (ep)
      list[count++] = AttributePathParams(ep, PowerSource::Id, power_features);
  }
  void set(ReadPrepareParams &params) {
    params.mpAttributePathParamsList = list;
    params.mAttributePathParamsListSize = count;
  }
};

inline Value decode_value(unsigned i, TLV::TLVReader &data) {
  if (data.GetType() == TLV::kTLVType_Null)
    return {AIR_NULL, 0};
  if (i == Temperature) {
    int16_t v;
    return data.Get(v) == CHIP_NO_ERROR ? temperature(v) : Value{};
  }
  if (i == Humidity) {
    uint16_t v;
    return data.Get(v) == CHIP_NO_ERROR ? humidity(v) : Value{};
  }
  float v;
  if (data.Get(v) != CHIP_NO_ERROR)
    return {};
  return concentration(v);
}

class Receiver : public ReadClient::Callback {
public:
  const Target target;
  explicit Receiver(const Target &t) : target(t) {}
  void OnReportBegin() override { report = {}; }
  void OnAttributeData(const ConcreteDataAttributePath &p, TLV::TLVReader *data,
                       const StatusIB &status) override {
    bool ok = data && status.mStatus == Protocols::InteractionModel::Status::Success &&
              !p.IsListOperation();
    using Status = Protocols::InteractionModel::Status;
    // Access denied gives no evidence that an ICD or bridged device is absent.
    const bool absent = status.mStatus == Status::UnsupportedCluster;
    if (p.mEndpointId == 0 && p.mClusterId == IcdManagement::Id && p.mAttributeId == icd_mode) {
      report.icd_seen = true;
      report.power.icd = !absent;
      return;
    }
    if ((p.mEndpointId == 0 || p.mEndpointId == target.key.endpoint) &&
        p.mClusterId == PowerSource::Id && p.mAttributeId == power_features) {
      const bool root = p.mEndpointId == 0;
      uint32_t features;
      Power::Kind kind = absent ? Power::Absent : Power::Unknown;
      if (ok && data->Get(features) == CHIP_NO_ERROR) {
        if (features & static_cast<uint32_t>(PowerSource::Feature::kBattery))
          kind = Power::Battery;
        else if (features & static_cast<uint32_t>(PowerSource::Feature::kWired))
          kind = Power::Mains;
      }
      if (root) {
        report.root_power_seen = true;
        report.power.root = kind;
      }
      if (p.mEndpointId == target.key.endpoint) {
        report.endpoint_power_seen = true;
        report.power.endpoint = kind;
      }
      return;
    }
    const bool root =
        p.mEndpointId == 0 && p.mClusterId == BasicInformation::Id && p.mAttributeId == root_label;
    const bool endpoint = p.mEndpointId == target.key.endpoint &&
                          p.mClusterId == BridgedDeviceBasicInformation::Id &&
                          p.mAttributeId == endpoint_label;
    if (root || endpoint) {
      (root ? report.root_seen : report.endpoint_seen) = true;
      if (endpoint)
        report.power.bridged = !absent;
      CharSpan text;
      auto &name = root ? report.root : report.endpoint;
      name = {};
      if (ok && data->Get(text) == CHIP_NO_ERROR)
        name.assign(text.data(), text.size());
      return;
    }
    unsigned i = channel(p.mClusterId);
    if (p.mEndpointId != target.key.endpoint || i == Count || !(target.channels & bit(i)))
      return;
    const uint8_t b = bit(i);
    if (p.mAttributeId != measured && !(p.mAttributeId == unit && (pollutants & b)))
      return;
    if (!ok) {
      if (p.mAttributeId == unit && status.mStatus == Status::UnsupportedAttribute) {
        report.units |= b;
        report.qualified &= ~b;
      } else {
        report.revoked |= b;
      }
    } else if (p.mAttributeId == unit) {
      uint8_t v;
      const auto expected = i == TVOC ? Unit::kPpb : Unit::kUgm3;
      if (!(report.units & b) && data->Get(v) == CHIP_NO_ERROR &&
          v == static_cast<uint8_t>(expected))
        report.qualified |= b;
      else
        report.qualified &= ~b;
      report.units |= b;
    } else {
      auto &value = report.values[i];
      value = (report.measured & b) ? Value{} : decode_value(i, *data);
      report.measured |= b;
      report.version[i] = p.mDataVersion.ValueOr(0);
    }
  }

protected:
  Report report;
};
} // namespace binding_sources
