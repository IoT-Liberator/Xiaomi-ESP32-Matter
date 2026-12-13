#include "matter_binding.h"
#include "matter_features.h"
#include <app/InteractionModelEngine.h>
#include <app/ReadClient.h>
#include <app/clusters/bindings/binding-table.h>
#include <app/server/Server.h>
#include <cmath>
#include <esp_timer.h>
#include <lib/support/CHIPMem.h>

using namespace chip;
using namespace chip::app;
using namespace chip::app::Clusters;
namespace {
namespace PM = Pm25ConcentrationMeasurement;
uint64_t now_ms() { return esp_timer_get_time() / 1000; }
class Source final : public ReadClient::Callback {
public:
  ReadClient *client = nullptr;
  AttributePathParams paths[2];
  ScopedNodeId peer;
  EndpointId endpoint = kInvalidEndpointId;
  bool valid = false, unit_ok = false, done = false;
  float value = 0;
  uint64_t received_ms = 0, retry_ms = 0;
  void clear() {
    valid = false;
    unit_ok = false;
    received_ms = 0;
  }
  void stop() {
    clear();
    if (client) {
      Platform::Delete(client);
      client = nullptr;
    }
    done = false;
  }
  void OnAttributeData(const ConcreteDataAttributePath &p, TLV::TLVReader *data,
                       const StatusIB &status) override {
    if (p.mEndpointId != endpoint || p.mClusterId != PM::Id)
      return;
    if (status.mStatus != Protocols::InteractionModel::Status::Success || !data) {
      if (p.mAttributeId == PM::Attributes::MeasuredValue::Id)
        valid = false;
      if (p.mAttributeId == PM::Attributes::MeasurementUnit::Id)
        unit_ok = false;
      return;
    }
    if (p.mAttributeId == PM::Attributes::MeasurementUnit::Id) {
      uint8_t unit;
      unit_ok = DataModel::Decode(*data, unit) == CHIP_NO_ERROR && unit == 4;
    } else if (p.mAttributeId == PM::Attributes::MeasuredValue::Id) {
      DataModel::Nullable<float> decoded;
      valid = DataModel::Decode(*data, decoded) == CHIP_NO_ERROR && !decoded.IsNull() &&
              std::isfinite(decoded.Value()) && decoded.Value() >= 0 &&
              decoded.Value() <= PURIFIER_PM_MAX;
      if (valid) {
        value = decoded.Value();
        received_ms = now_ms();
      }
    }
  }
  void NotifySubscriptionStillActive(const ReadClient &) override {
    // A successful subscription heartbeat confirms unchanged cached data as well.
    if (valid && unit_ok)
      received_ms = now_ms();
  }
  CHIP_ERROR OnResubscriptionNeeded(ReadClient *c, CHIP_ERROR error) override {
    clear();
    return ReadClient::Callback::OnResubscriptionNeeded(c, error);
  }
  void OnError(CHIP_ERROR) override { clear(); }
  void OnDone(ReadClient *) override {
    clear();
    done = true;
    retry_ms = now_ms() + 30000;
  }
  // Paths are members and outlive the owned ReadClient, including cancellation.
  void OnDeallocatePaths(ReadPrepareParams &&) override {}
  void start() {
    clear();
    done = false;
    paths[0] = AttributePathParams(endpoint, PM::Id, PM::Attributes::MeasuredValue::Id);
    paths[1] = AttributePathParams(endpoint, PM::Id, PM::Attributes::MeasurementUnit::Id);
    client = Platform::New<ReadClient>(InteractionModelEngine::GetInstance(), nullptr, *this,
                                       ReadClient::InteractionType::Subscribe);
    if (!client) {
      retry_ms = now_ms() + 30000;
      return;
    }
    ReadPrepareParams params;
    params.mpAttributePathParamsList = paths;
    params.mAttributePathParamsListSize = 2;
    params.mMinIntervalFloorSeconds = 1;
    params.mMaxIntervalCeilingSeconds = 30;
    params.mKeepSubscriptions = true;
    if (client->SendAutoResubscribeRequest(peer, std::move(params)) != CHIP_NO_ERROR) {
      stop();
      retry_ms = now_ms() + 30000;
    }
  }
} source;
bool selected(Binding::TableEntry &chosen) {
  unsigned count = 0;
  for (const auto &entry : Binding::Table::GetInstance()) {
    if (entry.type == Binding::MATTER_UNICAST_BINDING && entry.local == 1 &&
        entry.clusterId.has_value() && entry.clusterId.value() == PM::Id &&
        Server::GetInstance().GetFabricTable().FindFabricWithIndex(entry.fabricIndex)) {
      chosen = entry;
      ++count;
    }
  }
  return count == 1;
}
bool matches(const Binding::TableEntry &entry) {
  return source.peer == ScopedNodeId(entry.nodeId, entry.fabricIndex) &&
         source.endpoint == entry.remote;
}
} // namespace
bool matter_binding_init(esp_matter::endpoint_t *ep) {
  esp_matter::cluster::binding::config_t config;
  esp_matter::cluster::pm25_concentration_measurement::config_t pm;
  return esp_matter::cluster::binding::create(ep, &config, esp_matter::CLUSTER_FLAG_SERVER) &&
         esp_matter::cluster::pm25_concentration_measurement::create(
             ep, &pm, esp_matter::CLUSTER_FLAG_CLIENT);
}
void matter_binding_poll() {
  Binding::TableEntry chosen;
  if (!selected(chosen)) {
    source.stop();
    source.endpoint = kInvalidEndpointId;
    return;
  }
  if (!matches(chosen)) {
    source.stop();
    source.peer = ScopedNodeId(chosen.nodeId, chosen.fabricIndex);
    source.endpoint = chosen.remote;
    source.retry_ms = 0;
  }
  if (source.done)
    source.stop();
  if (!source.client && now_ms() >= source.retry_ms)
    source.start();
}
bool matter_binding_pm(float *value) {
  Binding::TableEntry chosen;
  // Recheck table on every use: a binding/fabric removal invalidates before the next poll.
  if (!value || !selected(chosen) || !matches(chosen) || !source.valid || !source.unit_ok ||
      now_ms() - source.received_ms > 90000)
    return false;
  *value = source.value;
  return true;
}
