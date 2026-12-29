#include "binding_chip_stub.h"
#include "matter_binding.cpp"
#include <cstdio>

namespace {
using Status = Protocols::InteractionModel::Status;
auto &table = Binding::Table::GetInstance();
auto &sub = ReadClient::subscription;
auto &readback = ReadClient::read;
struct Observation {
  uint8_t slot, channel;
  air_state_t state;
  uint16_t value;
  uint32_t when, lifetime;
};
struct Registration {
  uint8_t channels = 0;
  std::string label;
} registered[capacity];
std::vector<Observation> observations;
air_mode_t mode = AIR_COOPERATIVE;
unsigned cancellations, unbinds;

void remove_all() {
  table.clear();
  DeviceLayer::ChipDeviceEvent event{DeviceLayer::DeviceEventType::kBindingsChangedViaCluster};
  DeviceLayer::PlatformMgr().notify(&event, 0);
  assert(!sub && !readback);
  for (auto &r : registered)
    assert(!r.channels);
  observations.clear();
}

template <typename T>
void send(EndpointId ep, ClusterId cluster, AttributeId attr, T data, uint32_t version = 1,
          ReadClient *client = sub) {
  TLV::TLVReader reader{data};
  ConcreteDataAttributePath path(ep, cluster, attr);
  path.mDataVersion.v = version;
  client->callback.OnAttributeData(path, &reader, {Status::Success});
}
void initial_pm(float value, bool mains = false) {
  sub->callback.OnReportBegin();
  send(2, clusters[PM25], measured, value);
  send(2, clusters[PM25], unit, uint8_t(4));
  if (mains) {
    send(2, PowerSource::Id, power_features, uint32_t(1));
    sub->callback.OnAttributeData({0, IcdManagement::Id, icd_mode}, nullptr,
                                  {Status::UnsupportedCluster});
  }
  sub->callback.OnReportEnd();
  assert(observations.empty());
  sub->callback.OnSubscriptionEstablished(42);
}

void selection_and_isolation() {
  assert(matter_binding_init(nullptr));
  assert(esp_matter::cluster::clients.size() == Count);
  matter_binding_poll();
  assert(!sub);
  table = {{1234, 1, 2, 0x42a},
           {1, 3, 2, 0x42a},
           {2, 1, 2, 0x42a, Binding::MATTER_MULTICAST_BINDING},
           {3, 1, kInvalidEndpointId, 0x42a},
           {3, 1, 3, 0x40d},
           {4, 1, 2, 0x42a, 0, 3}};
  assert(!selected().size);
  table = {{91, 1, 2, 0x42a},
           {91, 1, 2, 0x42d},
           {91, 1, 2, 0x42a},
           {91, 2, 2, 0x42a},
           {91, 2, 3, std::nullopt}};
  assert(selected().size == 3 && selected().entries[0].channels == 5);
  assert(selected().entries[2].channels == all);
  matter_binding_poll();
  initial_pm(12);
  uint8_t slot;
  assert(matter_binding_slot(1, 91, 2, &slot) && slot == 0);
  assert(!matter_binding_slot(2, 91, 2, &slot));
  assert(!matter_binding_slot(1, 91, 3, &slot));
  observations.clear();
  matter_binding_poll();
  initial_pm(34);
  assert(matter_binding_slot(2, 91, 2, &slot) && slot == 1);
  auto &fabric = Server::GetInstance().fabrics;
  using Change = Access::AccessControl::EntryListener::ChangeType;
  auto *acl = Access::GetAccessControl().listener;
  assert(acl && cancellations == 0);
  for (auto action : {Change::kAdded, Change::kUpdated, Change::kRemoved})
    acl->OnEntryChanged(nullptr, 1, 0, nullptr, action);
  assert(cancellations == 3 && registered[0].channels && registered[1].channels);
  fabric.delegate->FabricWillBeRemoved(fabric, 1);
  assert(cancellations == 4);
  assert(!registered[0].channels && registered[1].channels == 1);
  table.erase(table.begin(), table.begin() + 3);
  assert(matter_binding_slot(2, 91, 2, &slot) && slot == 1);
  for (unsigned i = 0; i < 10; ++i)
    table.push_back({100u + i, 2, 2, 0x42a});
  table.push_back({91, 2, 2, 0x42c});
  assert(selected().size == capacity && selected().entries[0].channels == 3);
  for (unsigned i = 0; i < capacity; ++i)
    matter_binding_poll();
  for (auto *source : sources)
    assert(source);
  assert(!find({109, 2, 2}));
  fabric.delegate->OnFabricUpdated(fabric, 2);
  assert(cancellations == 5 && !sub);
  remove_all();
}

void cadence_and_freshness() {
  clock_ms = 0;
  table = {{91, 1, 2, 0x42a}};
  matter_binding_poll();
  assert(sub->params.mMinIntervalFloorSeconds == 30 &&
         sub->params.mMaxIntervalCeilingSeconds == 300);
  initial_pm(34, true); // Wired evidence changes the policy, outside callbacks.
  matter_binding_poll();
  assert(sub->params.mMinIntervalFloorSeconds == 5 && sub->params.mMaxIntervalCeilingSeconds == 60);
  initial_pm(34, true);
  assert(observations.size() == 1 && observations.back().lifetime == 66000);
  auto *client = sub;
  mode = AIR_PENDING;
  matter_binding_poll();
  mode = AIR_COOPERATIVE;
  matter_binding_poll();
  assert(sub == client);
  clock_ms = 5000;
  sub->callback.OnReportBegin();
  send(0, BasicInformation::Id, root_label, std::string("Baie"));
  send(2, clusters[PM25], measured, 34.0f);
  sub->callback.OnReportEnd();
  assert(registered[0].label == "Baie" && observations.size() == 1);
  clock_ms = 53999;
  sub->callback.NotifySubscriptionStillActive(*sub);
  assert(!readback);
  clock_ms = 59999;
  matter_binding_poll();
  assert(!readback);
  sub->callback.NotifySubscriptionStillActive(*sub);
  assert(readback && observations.size() == 1);
  clock_ms = 66000;
  assert(observations.size() == 1 &&
         observations.back().when + observations.back().lifetime == clock_ms);
  readback->callback.OnReportBegin();
  send(2, clusters[PM25], measured, 34.0f, 1, readback);
  send(2, clusters[PM25], unit, uint8_t(4), 1, readback);
  readback->callback.OnReportEnd();
  readback->callback.OnDone(readback);
  assert(observations.size() == 2 && observations.back().when == 59999);
  assert(observations.back().value == 34);
  matter_binding_poll();
  clock_ms = 113998;
  sub->callback.NotifySubscriptionStillActive(*sub);
  assert(!readback); // 53,999 ms since previous request.
  clock_ms = 120000;
  sub->callback.NotifySubscriptionStillActive(*sub);
  assert(readback);
  sub->callback.OnResubscriptionNeeded(sub, 1);
  readback->callback.OnReportBegin();
  send(2, clusters[PM25], measured, 99.0f, 2, readback);
  readback->callback.OnReportEnd();
  assert(observations.size() == 2 && !registered[0].channels);
  observations.clear();
  initial_pm(40, true);
  assert(observations.back().value == 40);
  sub->callback.OnReportBegin();
  send(0, IcdManagement::Id, icd_mode, uint8_t(1));
  sub->callback.OnReportEnd();
  matter_binding_poll();
  assert(sub->params.mMinIntervalFloorSeconds == 30 &&
         sub->params.mMaxIntervalCeilingSeconds == 300);
  observations.clear();
  initial_pm(20);
  assert(observations.back().lifetime == 330000);
  clock_ms += 269999;
  sub->callback.NotifySubscriptionStillActive(*sub);
  assert(!readback);
  ++clock_ms;
  matter_binding_poll();
  assert(!readback);
  sub->callback.NotifySubscriptionStillActive(*sub);
  assert(readback);
  readback->callback.OnError(CHIP_IM_GLOBAL_STATUS(AccessRestricted));
  readback->callback.OnDone(readback);
  assert(!registered[0].channels);
  remove_all();
}

// The subscription and the confirming Read can deliver different subsets of metadata.
void start_wired_confirmation() {
  clock_ms = 0;
  table = {{91, 1, 2, clusters[PM25]}};
  matter_binding_poll();
  initial_pm(34, true);
  matter_binding_poll();
  initial_pm(34, true);
  assert(sub->params.mMinIntervalFloorSeconds == 5);
  clock_ms = 60000;
  sub->callback.NotifySubscriptionStillActive(*sub);
  assert(readback);
  readback->callback.OnReportBegin();
}

void finish_confirmation() {
  send(2, clusters[PM25], measured, 34.0f, 1, readback);
  send(2, clusters[PM25], unit, uint8_t(4), 1, readback);
  readback->callback.OnReportEnd();
  readback->callback.OnDone(readback);
  matter_binding_poll();
}

void overlapping_metadata() {
  constexpr auto battery = static_cast<uint32_t>(PowerSource::Feature::kBattery);
  constexpr auto mains = static_cast<uint32_t>(PowerSource::Feature::kWired);
  for (auto evidence : {PowerSource::Id, IcdManagement::Id}) {
    start_wired_confirmation();
    sub->callback.OnReportBegin();
    send(2, BridgedDeviceBasicInformation::Id, endpoint_label, std::string("Office"));
    sub->callback.OnReportEnd();
    if (evidence == PowerSource::Id)
      send(2, PowerSource::Id, power_features, battery, 2, readback);
    else
      send(0, IcdManagement::Id, icd_mode, uint8_t(1), 2, readback);
    finish_confirmation();
    assert(sub->params.mMinIntervalFloorSeconds == 30);
    assert(sub->params.mMaxIntervalCeilingSeconds == 300);
    observations.clear();
    initial_pm(34);
    assert(observations.back().lifetime == 330000);
    remove_all();
  }

  // A newer wired report for exactly the same path wins over an older battery Read.
  start_wired_confirmation();
  send(2, PowerSource::Id, power_features, battery, 2, readback);
  send(2, BridgedDeviceBasicInformation::Id, endpoint_label, std::string("Office"), 1, readback);
  sub->callback.OnReportBegin();
  send(2, PowerSource::Id, power_features, mains, 3);
  send(0, BasicInformation::Id, root_label, std::string("Root"));
  sub->callback.OnReportEnd();
  finish_confirmation();
  assert(sub->params.mMinIntervalFloorSeconds == 5 && sub->params.mMaxIntervalCeilingSeconds == 60);
  assert(observations.back().lifetime == 66000 && registered[0].label == "Office");
  remove_all();

  // A report for the endpoint cannot hide battery evidence at the root.
  start_wired_confirmation();
  sub->callback.OnReportBegin();
  send(2, PowerSource::Id, power_features, mains, 2);
  sub->callback.OnReportEnd();
  send(0, PowerSource::Id, power_features, battery, 1, readback);
  finish_confirmation();
  assert(sub->params.mMinIntervalFloorSeconds == 30);
  remove_all();
}

void late_and_revoked() {
  table = {{10, 1, 2, 0x42a}};
  matter_binding_poll();
  sub->callback.OnReportBegin();
  send(0, PowerSource::Id, power_features, uint32_t(1));
  send(2, PowerSource::Id, power_features, uint32_t(2));
  send(2, clusters[PM25], measured, 12.0f);
  send(2, clusters[PM25], unit, uint8_t(4));
  sub->callback.OnReportEnd();
  sub->callback.OnSubscriptionEstablished(42);
  assert(observations.back().lifetime == 330000);
  clock_ms += 300000;
  sub->callback.NotifySubscriptionStillActive(*sub);
  assert(readback);
  readback->callback.OnReportBegin();
  send(2, clusters[PM25], measured, 100.0f, 1, readback);
  send(2, clusters[PM25], unit, uint8_t(4), 1, readback);
  send(0, BasicInformation::Id, root_label, std::string("Old"), 1, readback);
  sub->callback.OnReportBegin();
  send(2, clusters[PM25], measured, 12.0f, 2);
  send(0, BasicInformation::Id, root_label, std::string("New"), 2);
  sub->callback.OnReportEnd();
  readback->callback.OnReportEnd();
  readback->callback.OnDone(readback);
  assert(observations.size() == 2 && observations.back().value == 12);
  assert(registered[0].label == "New");
  matter_binding_poll();
  clock_ms += 300000;
  sub->callback.NotifySubscriptionStillActive(*sub);
  assert(readback);
  readback->callback.OnError(CHIP_IM_GLOBAL_STATUS(UnsupportedAccess));
  readback->callback.OnDone(readback);
  assert(!registered[0].channels);
  sub->callback.OnDone(sub);
  matter_binding_poll();
  assert(!readback && !sub);
  clock_ms += 30000;
  matter_binding_poll();
  assert(sub);
  observations.clear();
  initial_pm(16);
  sub->callback.OnReportBegin();
  sub->callback.OnAttributeData({2, clusters[PM25], unit}, nullptr, {Status::UnsupportedAttribute});
  sub->callback.OnReportEnd();
  assert(observations.back().state == AIR_INVALID);
  table.clear();
  sub->callback.OnReportBegin();
  send(2, clusters[PM25], measured, 200.0f, 3);
  sub->callback.OnReportEnd();
  assert(observations.size() == 2 && !registered[0].channels);
  remove_all();
}

void measurements() {
  table = {{91, 1, 2, std::nullopt}};
  matter_binding_poll();
  assert(sub->params.mAttributePathParamsListSize == 15);
  sub->callback.OnReportBegin();
  send(0, BasicInformation::Id, root_label, std::string("Kitchen"));
  send(2, BridgedDeviceBasicInformation::Id, endpoint_label, std::string("Bucătărie"));
  send(2, clusters[PM25], measured, 20.0f);
  send(2, clusters[PM1], measured, 0.0f);
  send(2, clusters[PM10], measured, 80.0f);
  send(2, clusters[TVOC], measured, 50.5f);
  send(2, clusters[Temperature], measured, int16_t(-125));
  send(2, clusters[Humidity], measured, uint16_t(9997));
  for (unsigned i = 0; i <= TVOC; ++i)
    send(2, clusters[i], unit, uint8_t(i == TVOC ? 1 : 4));
  sub->callback.OnReportEnd();
  sub->callback.OnSubscriptionEstablished(1);
  assert(registered[0].label == "Bucătărie" && registered[0].channels == all);
  assert(observations.size() == Count);
  uint16_t expected[] = {20, 0, 80, 51, static_cast<uint16_t>(-13), 1000};
  for (unsigned i = 0; i < Count; ++i)
    assert(observations[i].state == AIR_VALID && observations[i].channel == i &&
           observations[i].value == expected[i]);
  sub->callback.OnReportBegin();
  send(2, clusters[PM10], measured, std::monostate{}, 2);
  send(2, clusters[TVOC], unit, uint8_t(4));
  send(2, clusters[Temperature], measured, 27.1f, 2);
  send(3, clusters[Humidity], measured, uint16_t(13000), 2);
  sub->callback.OnReportEnd();
  assert(observations.size() == Count + 3 && observations[Count].state == AIR_NULL);
  assert(observations[Count + 1].state == AIR_INVALID &&
         observations[Count + 2].state == AIR_INVALID);
  sub->callback.OnReportBegin();
  send(2, clusters[TVOC], unit, uint8_t(1));
  sub->callback.OnReportEnd();
  assert(observations.size() == Count + 3);
  sub->callback.OnReportBegin();
  sub->callback.OnAttributeData({2, clusters[PM25], measured}, nullptr,
                                {Status::UnsupportedAccess});
  sub->callback.OnReportEnd();
  assert(registered[0].channels == (all & ~bit(PM25)));
  sub->callback.OnError(1);
  assert(!registered[0].channels);
  remove_all();
}

void overlapping_denial() {
  table = {{10, 1, 2, clusters[PM25]}, {10, 1, 2, clusters[PM10]}};
  matter_binding_poll();
  sub->callback.OnReportBegin();
  send(2, clusters[PM25], measured, 12.0f);
  send(2, clusters[PM25], unit, uint8_t(4));
  send(2, clusters[PM10], measured, 21.0f);
  send(2, clusters[PM10], unit, uint8_t(4));
  sub->callback.OnReportEnd();
  sub->callback.OnSubscriptionEstablished(42);
  clock_ms += 299999;
  sub->callback.OnReportBegin();
  send(2, clusters[PM25], measured, 13.0f, 2);
  sub->callback.OnReportEnd();
  sub->callback.NotifySubscriptionStillActive(*sub);
  assert(readback); // PM10 is due even though PM2.5 was just delivered.
  readback->callback.OnReportBegin();
  sub->callback.OnReportBegin();
  send(2, clusters[PM10], measured, 22.0f, 2);
  send(2, clusters[PM25], measured, 14.0f, 3);
  sub->callback.OnReportEnd();
  unsigned before = unbinds;
  readback->callback.OnAttributeData({2, clusters[PM10], measured}, nullptr,
                                     {Status::AccessRestricted});
  send(2, clusters[PM25], measured, 13.0f, 2, readback);
  readback->callback.OnReportEnd();
  readback->callback.OnDone(readback);
  assert(observations.at(3).channel == PM25 && observations.at(3).value == 14 &&
         registered[0].channels == bit(PM25));
  assert(unbinds == before && observations.size() == 5);
  clock_ms += 330000;
  assert(observations.back().when + observations.back().lifetime == clock_ms);
  sub->callback.OnReportBegin();
  sub->callback.OnAttributeData({2, clusters[PM25], measured}, nullptr,
                                {Status::UnsupportedAccess});
  sub->callback.OnReportEnd();
  assert(unbinds == before + 1);
  remove_all();
}

void optional_metadata() {
  for (auto ambiguous : {Status::UnsupportedAttribute, Status::UnsupportedAccess,
                         Status::AccessRestricted, Status::UnsupportedCluster}) {
    for (bool check_icd : {false, true}) {
      table = {{10, 1, 2, clusters[PM25]}};
      matter_binding_poll();
      sub->callback.OnReportBegin();
      send(0, PowerSource::Id, power_features, uint32_t(1));
      sub->callback.OnAttributeData({2, PowerSource::Id, power_features}, nullptr,
                                    {Status::UnsupportedCluster});
      sub->callback.OnAttributeData({2, BridgedDeviceBasicInformation::Id, endpoint_label}, nullptr,
                                    {check_icd ? Status::UnsupportedCluster : ambiguous});
      sub->callback.OnAttributeData({0, IcdManagement::Id, icd_mode}, nullptr,
                                    {check_icd ? ambiguous : Status::UnsupportedCluster});
      sub->callback.OnReportEnd();
      sub->callback.OnSubscriptionEstablished(42);
      matter_binding_poll();
      assert(sub->params.mMinIntervalFloorSeconds ==
             (ambiguous == Status::UnsupportedCluster ? 5 : 30));
      remove_all();
    }
  }
}

void repeated_disconnects() {
  table = {{10, 1, 2, clusters[PM25]}, {10, 2, 2, clusters[PM25]}};
  for (unsigned i = 0; i < 2; ++i) {
    matter_binding_poll();
    observations.clear();
    initial_pm(12 + i);
    sub->callback.OnReportBegin();
    send(0, BasicInformation::Id, root_label, std::string("Office"));
    sub->callback.OnReportEnd();
  }
  assert(registered[0].label == registered[1].label && registered[0].label == "Office");
  for (unsigned cycle = 0; cycle < 100; ++cycle) {
    clock_ms += 300000;
    sub->callback.NotifySubscriptionStillActive(*sub);
    assert(readback);
    sub->callback.OnResubscriptionNeeded(sub, 1);
    observations.clear();
    readback->callback.OnReportBegin();
    send(2, clusters[PM25], measured, 99.0f, 1, readback);
    readback->callback.OnReportEnd();
    readback->callback.OnDone(readback);
    sub->callback.OnError(1);
    sub->callback.OnDone(sub);
    matter_binding_poll();
    assert(!sub && !readback && observations.empty());
    assert(registered[0].channels && !registered[1].channels);
    clock_ms += 29999;
    matter_binding_poll();
    assert(!sub);
    ++clock_ms;
    matter_binding_poll();
    assert(sub);
    initial_pm(13);
    assert(observations.size() == 1 && observations.back().slot == 1);
  }
  remove_all();
}

void local_only_and_rejections() {
  mode = AIR_LOCAL_ONLY;
  table = {{91, 1, 2, std::nullopt}, {92, 1, 2, clusters[PM25]}};
  matter_binding_poll();
  assert(!sub && !selected().size);
  remove_all();
  for (auto bad : {-1.0f, NAN, INFINITY, 65535.1f})
    assert(concentration(bad).state == AIR_INVALID);
  assert(temperature(-27316).state == AIR_INVALID && humidity(10001).state == AIR_INVALID);
}
} // namespace

air_mode_t air_bridge_mode() { return mode; }
void air_bridge_bind(uint8_t slot, uint8_t channels, const char *name, size_t length) {
  registered[slot] = {channels, std::string(name, length)};
}
void air_bridge_unbind(uint8_t slot) {
  ++unbinds;
  registered[slot] = {};
}
void air_bridge_cancel_commands() { ++cancellations; }
void air_bridge_report(uint8_t slot, uint8_t i, air_state_t state, uint16_t value, uint32_t when,
                       uint32_t lifetime) {
  assert(registered[slot].channels & bit(i));
  observations.push_back({slot, i, state, value, when, lifetime});
}

int main() {
  selection_and_isolation();
  cadence_and_freshness();
  overlapping_metadata();
  late_and_revoked();
  measurements();
  overlapping_denial();
  optional_metadata();
  repeated_disconnects();
  local_only_and_rejections();
  puts("Binding callback simulation passed (host, no Matter transport)");
}
