#include "matter_binding.h"
#include "binding_attributes.h"
#include "purifier_endpoints.h"
#include <access/AccessControl.h>
#include <app/InteractionModelEngine.h>
#include <app/clusters/bindings/binding-table.h>
#include <app/server/Server.h>
#include <esp_timer.h>
#include <lib/support/CHIPMem.h>

namespace {
using namespace binding_sources;
uint64_t now_ms() { return esp_timer_get_time() / 1000; }

Selection selected() {
  Selection result;
  auto &fabrics = Server::GetInstance().GetFabricTable();
  // Keep active subscriptions during re-probing. A local-only companion
  // has no use for remote reports and must not consume sensor battery.
  if (air_bridge_mode() == AIR_LOCAL_ONLY)
    return result;
  for (const auto &entry : Binding::Table::GetInstance()) {
    if (entry.type != Binding::MATTER_UNICAST_BINDING || entry.local != PURIFIER_EP_CONTROL ||
        entry.remote == kInvalidEndpointId || !IsOperationalNodeId(entry.nodeId))
      continue;
    const auto *fabric = fabrics.FindFabricWithIndex(entry.fabricIndex);
    if (!fabric || fabric->GetNodeId() == entry.nodeId)
      continue;
    auto i = entry.clusterId ? channel(*entry.clusterId) : unsigned(Count);
    // An endpoint-wide unicast grant covers only the six recognized measurements.
    const uint8_t channels = !entry.clusterId ? all : i == Count ? 0 : bit(i);
    result.add({entry.nodeId, entry.remote, entry.fabricIndex}, channels);
  }
  return result;
}

class Source;
// A single-use Read piggybacks on an active peer. It never establishes CASE.
class Confirmation final : public Receiver {
public:
  Source *owner;
  // Only an update to the same path can supersede a value in the outstanding Read.
  void supersede(const Report &newer) {
    superseded |= newer.touched();
    root_power_updated |= newer.root_power_seen;
    endpoint_power_updated |= newer.endpoint_power_seen;
    icd_updated |= newer.icd_seen;
    root_label_updated |= newer.root_seen;
    endpoint_label_updated |= newer.endpoint_seen;
  }
  Confirmation(Source *source, const Target &target) : Receiver(target), owner(source) {}
  ~Confirmation() { Platform::Delete(client); }
  bool start(Paths &paths, const SessionHandle &session);
  void OnReportEnd() override;
  void OnError(CHIP_ERROR error) override;
  void OnDone(ReadClient *) override { owner = nullptr; }

private:
  uint8_t superseded = 0;
  bool root_power_updated = false, endpoint_power_updated = false, icd_updated = false;
  bool root_label_updated = false, endpoint_label_updated = false;
  ReadClient *client = nullptr;
  uint64_t requested = now_ms();
};

class Source final : public Receiver {
public:
  friend class Confirmation;
  const uint8_t slot;
  Readings readings;
  Source(uint8_t index, const Target &t) : Receiver(t), slot(index), paths(t) {}
  ~Source() {
    revoke();
    Platform::Delete(pending);
    Platform::Delete(client);
  }
  ScopedNodeId peer() const { return ScopedNodeId(target.key.node, target.key.fabric); }
  Cadence cadence() const { return fast ? wired : sleepy; }
  bool active() const { return established && readings.active(); }
  void poll(uint64_t now, bool &started) {
    if (pending && !pending->owner) {
      Platform::Delete(pending);
      pending = nullptr;
    }
    if (done) {
      Platform::Delete(client);
      client = nullptr;
      done = false;
    }
    if (!started && now >= retry_at && !client) {
      started = true;
      subscribe();
    }
  }

private:
  Paths paths;
  Confirmation *pending = nullptr;
  ReadClient *client = nullptr;
  Power power;
  bool established = false, done = false, receiving = false, fast = false;
  uint64_t retry_at = 0, received = 0, next_confirmation = 0;

  void subscribe() {
    retry_at = now_ms() + 30000;
    client = Platform::New<ReadClient>(InteractionModelEngine::GetInstance(), nullptr, *this,
                                       ReadClient::InteractionType::Subscribe);
    if (!client)
      return;
    ReadPrepareParams params;
    paths.set(params);
    params.mMinIntervalFloorSeconds = cadence().minimum_s;
    params.mMaxIntervalCeilingSeconds = cadence().heartbeat_s;
    params.mKeepSubscriptions = true;
    if (client->SendAutoResubscribeRequest(peer(), std::move(params)) != CHIP_NO_ERROR)
      done = true;
  }
  // CHIP invokes this for successful reports (including empty heartbeats).
  // It is a chance to ask for unchanged attributes while the device is awake,
  // never evidence that a sensor has supplied a new measurement.
  void NotifySubscriptionStillActive(const ReadClient &) override {
    auto now = now_ms();
    if (!established || receiving || pending || now < next_confirmation ||
        !readings.confirmation_due(now, cadence()) || !selected().contains(target))
      return;
    next_confirmation = now + cadence().confirm_after_ms();
    auto session = Server::GetInstance().GetSecureSessionManager().FindSecureSessionForNode(
        peer(), MakeOptional(Transport::SecureSession::Type::kCASE));
    if (!session.HasValue())
      return;
    pending = Platform::New<Confirmation>(this, target);
    if (pending && !pending->start(paths, session.Value())) {
      Platform::Delete(pending);
      pending = nullptr;
    }
  }
  void revoke() {
    if (pending && pending->owner)
      pending->owner = nullptr;
    readings.clear(slot);
    established = receiving = false;
    report = {};
  }
  bool apply_power(const Report &input) {
    update(power, input);
    if (fast == power.fast())
      return true;
    // The subscription interval is immutable. Recreate it outside callbacks
    // only when the power evidence changes the policy.
    fast = power.fast();
    revoke();
    done = true;
    retry_at = 0;
    return false;
  }
  void publish() {
    if (!selected().contains(target)) {
      revoke();
      done = true;
      return;
    }
    if (!apply_power(report))
      return;
    if (pending && pending->owner)
      pending->supersede(report);
    readings.consume(slot, target, report, received, cadence());
    report = {};
  }
  void OnReportBegin() override {
    Receiver::OnReportBegin();
    receiving = true;
    received = now_ms();
  }
  void OnReportEnd() override {
    receiving = false;
    if (established)
      publish();
  }
  void OnSubscriptionEstablished(SubscriptionId) override {
    power = {}; // Recommissioning can change every power attribute.
    established = true;
    next_confirmation = received + cadence().confirm_after_ms();
    publish(); // Release the priming report only after the SubscribeResponse.
  }
  CHIP_ERROR OnResubscriptionNeeded(ReadClient *c, CHIP_ERROR error) override {
    revoke();
    return ReadClient::Callback::OnResubscriptionNeeded(c, error);
  }
  void OnError(CHIP_ERROR) override { revoke(); }
  void OnDone(ReadClient *) override {
    revoke();
    done = true;
    retry_at = now_ms() + 30000;
  }
};

bool Confirmation::start(Paths &paths, const SessionHandle &session) {
  auto &exchanges = Server::GetInstance().GetExchangeManager();
  client = Platform::New<ReadClient>(InteractionModelEngine::GetInstance(), &exchanges, *this,
                                     ReadClient::InteractionType::Read);
  if (!client)
    return false;
  ReadPrepareParams params(session);
  paths.set(params);
  return client->SendRequest(params) == CHIP_NO_ERROR;
}

void Confirmation::OnError(CHIP_ERROR error) {
  if (owner && (error == CHIP_IM_GLOBAL_STATUS(UnsupportedAccess) ||
                error == CHIP_IM_GLOBAL_STATUS(AccessRestricted)))
    owner->readings.clear(owner->slot);
}

void Confirmation::OnReportEnd() {
  if (owner && selected().contains(target)) {
    report.root_power_seen &= !root_power_updated;
    report.endpoint_power_seen &= !endpoint_power_updated;
    report.icd_seen &= !icd_updated;
    // The endpoint label also tells us whether this is a bridged device.
    report.endpoint_seen &= !endpoint_label_updated;
    if (!owner->apply_power(report))
      return;
    // No version filter was sent. Missing paths cannot qualify old values.
    report.revoked |= target.channels & ~report.measured & ~superseded;
    report.units |= target.channels & pollutants;
    // An absent label clears the cached name unless the subscription just replaced it.
    report.root_seen = !root_label_updated;
    report.endpoint_seen = !endpoint_label_updated;
    owner->readings.consume(owner->slot, target, report, requested, owner->cadence(), true,
                            superseded);
  }
}

Source *sources[capacity];
void cancel(Source *&source) {
  Platform::Delete(source);
  source = nullptr;
}

void reconcile(const Selection &wanted) {
  for (auto &source : sources)
    if (source && !wanted.contains(source->target))
      cancel(source);
}

class Lifecycle final : public FabricTable::Delegate, public Access::AccessControl::EntryListener {
public:
  bool listen() {
    if (!delegate) {
      delegate = Server::GetInstance().GetFabricTable().AddFabricDelegate(this) == CHIP_NO_ERROR;
      if (delegate)
        Access::GetAccessControl().AddEntryListener(*this);
    }
    if (!events)
      events = DeviceLayer::PlatformMgr().AddEventHandler(on_event) == CHIP_NO_ERROR;
    return delegate && events;
  }

private:
  bool events = false, delegate = false;
  static void on_event(const DeviceLayer::ChipDeviceEvent *event, intptr_t) {
    if (event->Type == DeviceLayer::DeviceEventType::kBindingsChangedViaCluster)
      reconcile(selected());
  }
  void OnEntryChanged(const Access::SubjectDescriptor *, FabricIndex, size_t,
                      const Access::AccessControl::Entry *, ChangeType) override {
    air_bridge_cancel_commands();
  }
  void FabricWillBeRemoved(const FabricTable &, FabricIndex fabric) override {
    air_bridge_cancel_commands();
    for (auto &source : sources)
      if (source && source->target.key.fabric == fabric)
        cancel(source);
  }
  void OnFabricUpdated(const FabricTable &table, FabricIndex fabric) override {
    FabricWillBeRemoved(table, fabric);
  }
} lifecycle;

Source *find(Identity key) {
  for (auto *source : sources)
    if (source && source->target.key == key)
      return source;
  return nullptr;
}
} // namespace

bool matter_binding_init(esp_matter::endpoint_t *ep) {
  esp_matter::cluster::binding::config_t config;
  if (!esp_matter::cluster::binding::create(ep, &config, esp_matter::CLUSTER_FLAG_SERVER))
    return false;
  for (auto id : clusters)
    if (!esp_matter::cluster::create(ep, id, esp_matter::CLUSTER_FLAG_CLIENT))
      return false;
  return true;
}

void matter_binding_poll() {
  if (!lifecycle.listen())
    return;
  auto wanted = selected();
  reconcile(wanted);
  for (unsigned i = 0; i < wanted.size; ++i) {
    const auto &target = wanted.entries[i];
    if (find(target.key))
      continue;
    for (uint8_t slot = 0; slot < capacity; ++slot)
      if (!sources[slot]) {
        sources[slot] = Platform::New<Source>(slot, target);
        break;
      }
  }
  bool started = false;
  const auto now = now_ms();
  for (auto *source : sources)
    if (source)
      source->poll(now, started);
}

bool matter_binding_slot(chip::FabricIndex fabric, chip::NodeId node, chip::EndpointId endpoint,
                         uint8_t *slot) {
  auto *source = find({node, endpoint, fabric});
  if (!slot || !source || !source->active() || !selected().contains(source->target))
    return false;
  *slot = source->slot;
  return true;
}
