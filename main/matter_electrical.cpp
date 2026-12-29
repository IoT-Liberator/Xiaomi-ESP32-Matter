#include "matter_electrical.h"
#include "purifier_endpoints.h"
#include <app/clusters/power-topology-server/PowerTopologyDelegate.h>
#include <app/reporting/reporting.h>
#include <climits>
#include <clusters/electrical_energy_measurement/integration.h>
#include <clusters/electrical_power_measurement/integration.h>
using namespace esp_matter;
using namespace chip;
using namespace chip::app;
using namespace chip::app::Clusters;
namespace {
constexpr EndpointId kElectrical = PURIFIER_EP_ELECTRICAL;
purifier_energy_t energy{};
namespace EPM = ElectricalPowerMeasurement;
namespace EEM = ElectricalEnergyMeasurement;
EPM::Structs::MeasurementAccuracyRangeStruct::Type power_range;
EEM::Structs::MeasurementAccuracyRangeStruct::Type energy_range;
EPM::Structs::MeasurementAccuracyStruct::Type power_accuracy;
class Topology final : public PowerTopology::Delegate {
public:
  CHIP_ERROR GetAvailableEndpointAtIndex(size_t, EndpointId &) override {
    return CHIP_ERROR_PROVIDER_LIST_EXHAUSTED;
  }
  CHIP_ERROR GetActiveEndpointAtIndex(size_t, EndpointId &) override {
    return CHIP_ERROR_PROVIDER_LIST_EXHAUSTED;
  }
} topology;
class Power final : public EPM::Delegate {
public:
  DataModel::Nullable<int64_t> value;
  EPM::PowerModeEnum GetPowerMode() override { return EPM::PowerModeEnum::kAc; }
  uint8_t GetNumberOfMeasurementTypes() override { return 1; }
  CHIP_ERROR StartAccuracyRead() override { return CHIP_NO_ERROR; }
  CHIP_ERROR EndAccuracyRead() override { return CHIP_NO_ERROR; }
  CHIP_ERROR GetAccuracyByIndex(uint8_t i,
                                EPM::Structs::MeasurementAccuracyStruct::Type &a) override {
    if (i)
      return CHIP_ERROR_PROVIDER_LIST_EXHAUSTED;
    a = power_accuracy;
    return CHIP_NO_ERROR;
  }
  CHIP_ERROR StartRangesRead() override { return CHIP_NO_ERROR; }
  CHIP_ERROR EndRangesRead() override { return CHIP_NO_ERROR; }
  CHIP_ERROR GetRangeByIndex(uint8_t, EPM::Structs::MeasurementRangeStruct::Type &) override {
    return CHIP_ERROR_PROVIDER_LIST_EXHAUSTED;
  }
  CHIP_ERROR StartHarmonicCurrentsRead() override { return CHIP_NO_ERROR; }
  CHIP_ERROR EndHarmonicCurrentsRead() override { return CHIP_NO_ERROR; }
  CHIP_ERROR GetHarmonicCurrentsByIndex(uint8_t,
                                        EPM::Structs::HarmonicMeasurementStruct::Type &) override {
    return CHIP_ERROR_PROVIDER_LIST_EXHAUSTED;
  }
  CHIP_ERROR StartHarmonicPhasesRead() override { return CHIP_NO_ERROR; }
  CHIP_ERROR EndHarmonicPhasesRead() override { return CHIP_NO_ERROR; }
  CHIP_ERROR GetHarmonicPhasesByIndex(uint8_t,
                                      EPM::Structs::HarmonicMeasurementStruct::Type &) override {
    return CHIP_ERROR_PROVIDER_LIST_EXHAUSTED;
  }
  DataModel::Nullable<int64_t> GetActivePower() override { return value; }
  DataModel::Nullable<int64_t> GetVoltage() override { return {}; }
  DataModel::Nullable<int64_t> GetActiveCurrent() override { return {}; }
  DataModel::Nullable<int64_t> GetReactiveCurrent() override { return {}; }
  DataModel::Nullable<int64_t> GetApparentCurrent() override { return {}; }
  DataModel::Nullable<int64_t> GetReactivePower() override { return {}; }
  DataModel::Nullable<int64_t> GetApparentPower() override { return {}; }
  DataModel::Nullable<int64_t> GetRMSVoltage() override { return {}; }
  DataModel::Nullable<int64_t> GetRMSCurrent() override { return {}; }
  DataModel::Nullable<int64_t> GetRMSPower() override { return {}; }
  DataModel::Nullable<int64_t> GetFrequency() override { return {}; }
  DataModel::Nullable<int64_t> GetPowerFactor() override { return {}; }
  DataModel::Nullable<int64_t> GetNeutralCurrent() override { return {}; }

} power;
} // namespace
void matter_electrical_invalidate() { energy.previous_valid = false; }
bool matter_electrical_init(node_t *node) {
  power_range.rangeMax = 100000;
  power_accuracy.measurementType = decltype(power_accuracy.measurementType)::kActivePower;
  power_accuracy.measured = false;
  power_accuracy.maxMeasuredValue = 100000;
  power_accuracy.accuracyRanges =
      DataModel::List<const EPM::Structs::MeasurementAccuracyRangeStruct::Type>(&power_range, 1);
  endpoint::electrical_sensor::config_t electrical;
  electrical.power_topology.delegate = &topology;
  electrical.power_topology.feature_flags =
      cluster::power_topology::feature::node_topology::get_id();
  auto &pc = electrical.with_electrical_power_measurement();
  pc.delegate = &power;
  pc.feature_flags = cluster::electrical_power_measurement::feature::alternating_current::get_id();
  electrical.with_electrical_energy_measurement().feature_flags =
      cluster::electrical_energy_measurement::feature::imported_energy::get_id() |
      cluster::electrical_energy_measurement::feature::cumulative_energy::get_id();
  auto *ep = endpoint::electrical_sensor::create(node, &electrical, ENDPOINT_FLAG_NONE, nullptr);
  return ep && endpoint::get_id(ep) == kElectrical &&
         cluster::electrical_energy_measurement::attribute::create_cumulative_energy_reset(
             cluster::get(ep, EEM::Id), nullptr, 0, 0);
}
uint64_t matter_electrical_update(const purifier_estimate_t &estimate, uint64_t now) {
  auto old = power.value;
  power.value = estimate.valid ? DataModel::Nullable<int64_t>(estimate.power_mw)
                               : DataModel::Nullable<int64_t>();
  if (old != power.value)
    MatterReportingAttributeChangeCallback(kElectrical, EPM::Id, EPM::Attributes::ActivePower::Id);
  purifier_energy_tick(&energy, static_cast<uint32_t>(now), estimate.valid, estimate.power_mw);
  static bool energy_initialized;
  if (!energy_initialized) {
    EEM::Structs::MeasurementAccuracyStruct::Type accuracy;
    energy_range.rangeMax = INT64_C(4611686018427387904);
    accuracy.measurementType = decltype(accuracy.measurementType)::kElectricalEnergy;
    accuracy.measured = false;
    accuracy.maxMeasuredValue = energy_range.rangeMax;
    accuracy.accuracyRanges =
        DataModel::List<const EEM::Structs::MeasurementAccuracyRangeStruct::Type>(&energy_range, 1);
    EEM::Structs::CumulativeEnergyResetStruct::Type reset;
    reset.importedResetSystime.SetValue(DataModel::Nullable<uint64_t>(0));
    energy_initialized =
        EEM::SetMeasurementAccuracy(kElectrical, accuracy) == CHIP_NO_ERROR &&
        EEM::SetCumulativeReset(
            kElectrical, DataModel::Nullable<EEM::Structs::CumulativeEnergyResetStruct::Type>(
                             reset)) == CHIP_NO_ERROR;
  }
  static uint64_t reported_ms;
  if (energy_initialized && estimate.valid && now - reported_ms >= 60000) {
    EEM::Structs::EnergyMeasurementStruct::Type measurement;
    measurement.energy = energy.milliwatt_ms / 3600000ULL;
    measurement.startSystime.SetValue(0);
    measurement.endSystime.SetValue(now);
    if (EEM::NotifyCumulativeEnergyMeasured(
            kElectrical,
            DataModel::Nullable<EEM::Structs::EnergyMeasurementStruct::Type>(measurement), {}))
      reported_ms = now;
  }
  return energy.covered_ms;
}
