#include "matter_features.h"
#include "matter_binding.h"
#include "matter_bridge.h"
#include "matter_electrical.h"
#include "matter_lan_token.h"
#include "matter_lifecycle.h"
#include "purifier_automation.h"
#include "purifier_settings.h"
#include "purifier_wire.h"
#include "sdkconfig.h"
#include "vendor_contract.h"
#if CONFIG_MCU_MIIO_EXT && PURIFIER_WITH_MB3
#include "matter_autocurve.h"
#endif
extern "C" {
#include "mcu_link.h"
#include "time_sntp.h"
#if CONFIG_MCU_MIIO_EXT && PURIFIER_WITH_MB3
#include "autocurve_link.h"
#include "mcu_port.h"
#endif
}
#include <app/clusters/air-quality-server/AirQualityCluster.h>
#include <app/clusters/operational-state-server/operational-state-server.h>
#include <app/clusters/resource-monitoring-server/ResourceMonitoringCluster.h>
#include <app/server-cluster/ServerClusterInterfaceRegistry.h>
#include <app/server/Server.h>
#include <atomic>
#include <clusters/time_synchronization/integration.h>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <esp_matter_data_model_provider.h>
#include <esp_timer.h>

using namespace esp_matter;
using namespace chip;
using namespace chip::app;
using namespace chip::app::Clusters;
using chip::Protocols::InteractionModel::Status;
namespace {
constexpr uint32_t Vendor = vendor_contract::Cluster;
purifier_average_t average{};
const auto &settings = purifier_settings::get();
uint64_t minute_end_ms; // the end of the current local minute, esp_timer clock
class AutomationAdapter final : public PurifierAutomationIO {
  bool PM(float *value) override { return matter_binding_pm(value); }
  bool RequestsPending() override { return mcu_link_requests_pending(); }
  bool ReadMode(double &mode, uint32_t &updated_ms, uint32_t &reference_ms) override {
    miot_mb3_value_t value;
    if (!mcu_link_get(PURIFIER_MODE, &value))
      return false;
    mode = value.number;
    updated_ms = value.updated_ms;
    reference_ms = value.reference_ms;
    return true;
  }
  bool ApplyMode(uint8_t mode) override { return mcu_link_set_mode(mode); }
  bool ApplySpeed(uint8_t speed) override { return matter_bridge_speed(speed); }
  // Only the schedule's rules use it: none of it is sent after the rule's minute.
  bool ApplyPowerMode(bool on, uint8_t mode) override {
#if CONFIG_MCU_MIIO_EXT && PURIFIER_WITH_MB3
    if (!PURIFIER_COMPANION)
      return matter_autocurve::program(on, mode, minute_end_ms);
#endif
    return mcu_link_set_power_mode(on, mode);
  }
} automation_adapter;
PurifierAutomation automation(automation_adapter);
uint64_t now_ms() { return esp_timer_get_time() / 1000; }
void report(uint16_t ep, uint32_t cluster_id, uint32_t id, esp_matter_attr_val_t value) {
  (void)attribute::report(ep, cluster_id, id, &value);
}
template <class T> T *server(uint16_t ep, uint32_t id) {
  return static_cast<T *>(
      data_model::provider::get_instance().registry().Get(ConcreteClusterPath(ep, id)));
}
class Filter final : public ResourceMonitoring::ResourceMonitoringCluster {
  bool valid = false;

public:
  explicit Filter(uint16_t ep)
      : ResourceMonitoringCluster(
            ep, HepaFilterMonitoring::Id,
            BitFlags<ResourceMonitoring::Feature>(ResourceMonitoring::Feature::kCondition,
                                                  ResourceMonitoring::Feature::kWarning),
            OptionalAttributeSet{}, ResourceMonitoring::DegradationDirectionEnum::kDown, false) {}
  DataModel::ActionReturnStatus ReadAttribute(const DataModel::ReadAttributeRequest &r,
                                              AttributeValueEncoder &e) override {
    if (!valid && (r.path.mAttributeId == ResourceMonitoring::Attributes::Condition::Id ||
                   r.path.mAttributeId == ResourceMonitoring::Attributes::ChangeIndication::Id))
      return Status::Failure;
    return ResourceMonitoringCluster::ReadAttribute(r, e);
  }
  void update(const purifier_sample_t &s) {
    if (valid != s.valid) {
      valid = s.valid;
      NotifyAttributeChanged(ResourceMonitoring::Attributes::Condition::Id);
      NotifyAttributeChanged(ResourceMonitoring::Attributes::ChangeIndication::Id);
    }
    if (valid) {
      UpdateCondition(s.value);
      UpdateChangeIndication(s.value == 0    ? ResourceMonitoring::ChangeIndicationEnum::kCritical
                             : s.value <= 10 ? ResourceMonitoring::ChangeIndicationEnum::kWarning
                                             : ResourceMonitoring::ChangeIndicationEnum::kOk);
    }
  }
};
LazyRegisteredServerCluster<Filter> filter;
void filter_init(uint16_t ep) {
  if (!filter.IsConstructed())
    filter.Create(ep);
  ESP_ERROR_CHECK(data_model::provider::get_instance().registry().Register(filter.Registration()) ==
                          CHIP_NO_ERROR
                      ? ESP_OK
                      : ESP_FAIL);
}
void filter_shutdown(uint16_t, ClusterShutdownType type) {
  if (!filter.IsConstructed())
    return;
  (void)data_model::provider::get_instance().registry().Unregister(&filter.Cluster(), type);
  if (type == ClusterShutdownType::kPermanentRemove)
    filter.Destroy();
}
class Operation final : public OperationalState::Delegate {
public:
  OperationalState::Instance *instance() { return GetInstance(); }
  DataModel::Nullable<uint32_t> GetCountdownTime() override { return {}; }
  CHIP_ERROR GetOperationalStateAtIndex(size_t i,
                                        OperationalState::GenericOperationalState &s) override {
    if (i > 3)
      return CHIP_ERROR_NOT_FOUND;
    const uint8_t ids[] = {0, 1, 3, 0x80};
    s.Set(ids[i],
          i == 3 ? MakeOptional(CharSpan::fromCharString("Telemetry unavailable")) : NullOptional);
    return CHIP_NO_ERROR;
  }
  CHIP_ERROR GetOperationalPhaseAtIndex(size_t, MutableCharSpan &) override {
    return CHIP_ERROR_NOT_FOUND;
  }
  void HandlePauseStateCallback(OperationalState::GenericOperationalError &e) override { e.Set(3); }
  void HandleResumeStateCallback(OperationalState::GenericOperationalError &e) override {
    e.Set(3);
  }
  void HandleStartStateCallback(OperationalState::GenericOperationalError &e) override { e.Set(3); }
  void HandleStopStateCallback(OperationalState::GenericOperationalError &e) override { e.Set(3); }
} operation;
class Clock final : public TimeSynchronization::Delegate {
public:
  bool IsNTPAddressValid(CharSpan) override { return false; }
  bool IsNTPAddressDomain(CharSpan) override { return false; }
  CHIP_ERROR UpdateTimeFromPlatformSource(
      Callback::Callback<TimeSynchronization::OnTimeSyncCompletion> *cb) override {
    if (!time_sync_sntp_valid())
      return CHIP_ERROR_NOT_IMPLEMENTED;
    cb->mCall(cb->mContext, TimeSynchronization::TimeSourceEnum::kNonMatterSNTP,
              TimeSynchronization::GranularityEnum::kMillisecondsGranularity);
    return CHIP_NO_ERROR;
  }
  void UTCTimeAvailabilityChanged(uint64_t) override { time_sync_set_matter_valid(true); }
  void TimeZoneListChanged(const Span<TimeSyncDataProvider::TimeZoneStore>) override {
    zone_written = true;
  }
  bool zone_written = false;
  void NotifyTimeFailure() override { time_sync_set_matter_valid(false); }
} clock_delegate;
void update_operation(const purifier_snapshot_t &s) {
  auto *instance = operation.instance();
  if (!instance)
    return;
  static uint16_t previous = UINT16_MAX;
  uint16_t state = purifier_operational_state(&s);
  if (previous == state)
    return;
  previous = state;
  if (state >= 0x100) {
    static const char *const modern[] = {"None",
                                         "Particle sensor fault",
                                         "Climate sensor fault",
                                         "Humidity sensor fault",
                                         "Filter missing",
                                         "Unknown",
                                         "Filter door open"};
    static const char *const smartmi[] = {"None", "Fan stall", "Fan stopped",
                                          "Particle sensor fault", "Climate sensor fault"};
    static const char *const mb3[] = {"None",
                                      "m1_run",
                                      "m1_stuck",
                                      "no_sensor",
                                      "Humidity sensor fault",
                                      "Temperature sensor fault",
                                      "Filter door open"};
    const char *const *labels = PURIFIER_MODERN ? modern : PURIFIER_ZA1 ? smartmi : mb3;
    const size_t count = PURIFIER_ZA1 ? std::size(smartmi) : std::size(mb3);
    static_assert(std::size(modern) == std::size(mb3));
    unsigned index = static_cast<unsigned>(state - 0x100);
    const char *label = index < count ? labels[index] : "fault";
    OperationalState::GenericOperationalError error(static_cast<uint8_t>(0x80 + state - 0x100),
                                                    MakeOptional(CharSpan::fromCharString(label)));
    instance->OnOperationalErrorDetected(error);
  } else
    (void)instance->SetOperationalState(state);
}
} // namespace
purifier_estimate_t matter_features_estimate(const purifier_snapshot_t &s) {
  return purifier_estimate(&settings.calibration, &s);
}
bool matter_features_external_enabled() { return automation.external_enabled(); }
void matter_features_manual() { automation.manual(now_ms()); }
bool matter_features_select_mode(uint8_t mode) { return automation.select_mode(mode, now_ms()); }
bool matter_features_step(uint8_t direction, bool wrap, bool lowest_off) {
  if (direction > 1 || !mcu_link_power_readback_ready())
    return false;
  purifier_snapshot_t s;
  matter_bridge_snapshot(&s);
  auto estimate = matter_features_estimate(s);
  if (!estimate.valid)
    return false;
  uint8_t current = !s.power.value                                          ? 0
                    : s.mode.valid && s.mode.value == 2 && s.favorite.valid ? s.favorite.value + 1
                                                                            : estimate.speed;
  uint8_t low = lowest_off ? 0 : 1;
  uint8_t target = direction == 0 ? (current < PURIFIER_LEVELS ? current + 1
                                     : wrap                    ? low
                                                               : PURIFIER_LEVELS)
                                  : (current > low ? current - 1
                                     : wrap        ? PURIFIER_LEVELS
                                                   : low);
  if (!matter_bridge_speed(target))
    return false;
  matter_features_manual();
  return true;
}
esp_err_t matter_features_attribute(uint32_t id, esp_matter_attr_val_t *v) {
  if (id == vendor_contract::Attribute::Buzzer && v->val.u8 > 1)
    return ESP_ERR_INVALID_ARG;
  if (id == vendor_contract::Attribute::Ionizer) {
    if (!PURIFIER_MODERN)
      return ESP_ERR_NOT_SUPPORTED;
    if (v->val.u8 > 1)
      return ESP_ERR_INVALID_ARG;
    return miot_map_set(PURIFIER_IONIZER, v->val.b ? "true" : "false") ? ESP_OK
                                                                       : ESP_ERR_INVALID_STATE;
  }
  if (id == vendor_contract::Attribute::Buzzer)
    return mcu_link_set_buzzer(v->val.b) ? ESP_OK : ESP_ERR_INVALID_STATE;
  if (id == vendor_contract::Attribute::AirPolicy) {
    if (v->val.u8 > 1)
      return ESP_ERR_INVALID_ARG;
    if (!purifier_settings::set_air_policy(v->val.u8))
      return ESP_FAIL;
    return ESP_OK;
  }
  if (id >= vendor_contract::Attribute::Schedule0 && id < vendor_contract::Attribute::MeanPM) {
    if (!purifier_schedule_valid(v->val.u32))
      return ESP_ERR_INVALID_ARG;
    if (!purifier_settings::set_rule(id - vendor_contract::Attribute::Schedule0, v->val.u32))
      return ESP_FAIL;
    return ESP_OK;
  }
  if (id < vendor_contract::Attribute::FullRPM || id > vendor_contract::Attribute::StandbyPower)
    return ESP_ERR_INVALID_ARG;
  auto next = settings.calibration;
  if (id == vendor_contract::Attribute::FullRPM)
    next.full_rpm = v->val.u16;
  if (id == vendor_contract::Attribute::FullPower)
    next.full_power_mw = v->val.u32;
  if (id == vendor_contract::Attribute::StandbyPower)
    next.standby_power_mw = v->val.u32;
  if (!purifier_calibration_valid(&next))
    return ESP_ERR_INVALID_ARG;
  if (!purifier_settings::set_calibration(next))
    return ESP_FAIL;
  matter_electrical_invalidate();
  return ESP_OK;
}
bool matter_features_init(node_t *node) {
  auto *ep = endpoint::get(node, 1);
  if (!matter_lifecycle_init(ep) || !matter_lan_token_init(ep))
    return false;
  cluster::groups::config_t groups;
  if (!cluster::groups::create(ep, &groups, CLUSTER_FLAG_SERVER) || !matter_binding_init(ep))
    return false;
  cluster::hepa_filter_monitoring::config_t hepa;
  auto *h = cluster::hepa_filter_monitoring::create(ep, &hepa, CLUSTER_FLAG_SERVER);
  cluster::hepa_filter_monitoring::feature::condition::config_t condition;
  condition.degradation_direction = 1;
  if (!h || cluster::hepa_filter_monitoring::feature::condition::add(h, &condition) != ESP_OK ||
      cluster::hepa_filter_monitoring::feature::warning::add(h) != ESP_OK ||
      cluster::set_init_and_shutdown_callbacks(h, filter_init, filter_shutdown) != ESP_OK)
    return false;
  cluster::operational_state::config_t op;
  op.delegate = &operation;
  if (!cluster::operational_state::create(ep, &op, CLUSTER_FLAG_SERVER))
    return false;
  auto *aq = cluster::get(endpoint::get(node, 2), AirQuality::Id);
  if (cluster::air_quality::feature::fair::add(aq) != ESP_OK ||
      cluster::air_quality::feature::moderate::add(aq) != ESP_OK ||
      cluster::air_quality::feature::very_poor::add(aq) != ESP_OK ||
      cluster::air_quality::feature::extremely_poor::add(aq) != ESP_OK)
    return false;
  cluster::time_synchronization::config_t ts;
  ts.delegate = &clock_delegate;
  auto *tc =
      cluster::time_synchronization::create(endpoint::get(node, 0), &ts, CLUSTER_FLAG_SERVER);
  cluster::time_synchronization::feature::time_zone::config_t tz;
  tz.time_zone_database = 2;
  if (!tc || cluster::time_synchronization::feature::time_zone::add(tc, &tz) != ESP_OK)
    return false;
  return matter_electrical_init(node);
}

/* What SNTP's last resort asks (docs/SERVICE_LIFECYCLE.md, "Time"), from the CHIP task. */
std::atomic<bool> time_rules{false}, time_zone{false};
void time_needs() {
  bool rules = false;
  for (uint32_t rule : settings.rules)
    rules = rules || (rule >> 31 && purifier_schedule_valid(rule));
#if CONFIG_MCU_MIIO_EXT && PURIFIER_WITH_MB3
  rules = rules || (!PURIFIER_COMPANION && matter_autocurve::rules_active());
#endif
  // A zone a controller wrote in this start, or one it stored before (read once): the cluster's
  // own default is a single unnamed zone at offset 0, and is not stored.
  static bool stored_checked, stored_zone;
  if (!stored_checked) {
    if (TimeSynchronization::GetClusterInstance()) {
      stored_checked = true;
      static TimeSyncDataProvider::TimeZoneStore stores[2];
      TimeSyncDataProvider::TimeZoneObj zones{Span<TimeSyncDataProvider::TimeZoneStore>(stores), 0};
      TimeSyncDataProvider provider; // the cluster's own is private; the same stored key
      provider.Init(Server::GetInstance().GetPersistentStorage());
      CHIP_ERROR err = provider.LoadTimeZone(zones);
      stored_zone =
          err == CHIP_ERROR_BUFFER_TOO_SMALL ||
          (err == CHIP_NO_ERROR &&
           (zones.validSize > 1 ||
            (zones.validSize == 1 && (stores[0].timeZone.offset != 0 || stores[0].name[0] != 0))));
    }
  }
  bool zone = clock_delegate.zone_written || stored_zone;
  time_rules.store(rules);
  time_zone.store(zone);
}
void matter_features_update(const purifier_snapshot_t &s) {
  uint64_t now = now_ms();
  time_needs();
#if CONFIG_MCU_MIIO_EXT && PURIFIER_WITH_MB3
  automation.observe(s, now,
                     !PURIFIER_COMPANION && s.mode.valid &&
                         matter_autocurve::context_mode(static_cast<uint8_t>(s.mode.value)));
#else
  automation.observe(s, now);
#endif
  miot_diagnostics_t diag;
  mcu_link_diagnostics(&diag);
  const uint32_t values[] = {diag.state,
                             static_cast<uint32_t>(diag.fault),
                             diag.expired_requests,
                             diag.rejected_requests,
                             diag.rx_errors,
                             diag.recoveries,
                             diag.malformed_lines,
                             diag.readback_seen ? diag.reference_ms - diag.last_readback_ms
                                                : UINT32_MAX,
                             diag.denied_lifecycle};
  for (unsigned i = 0; i < 9; ++i)
    report(1, Vendor, vendor_contract::DiagnosticAttributes[i], esp_matter_uint32(values[i]));
  report(1, Vendor, vendor_contract::Attribute::LifecycleResult,
         esp_matter_uint8(matter_lifecycle_result()));
  miot_mb3_value_t buzzer;
  if (mcu_link_get(PURIFIER_BUZZER, &buzzer) && buzzer.reference_ms - buzzer.updated_ms < 180000)
    report(1, Vendor, vendor_contract::Attribute::Buzzer,
           esp_matter_nullable_bool(buzzer.number != 0));
  else
    report(1, Vendor, vendor_contract::Attribute::Buzzer,
           esp_matter_nullable_bool(nullable<bool>()));
  auto fresh = [](uint16_t siid, uint16_t piid, miot_mb3_value_t *value) {
    return siid && mcu_link_get(siid, piid, value) &&
           value->reference_ms - value->updated_ms < 180000;
  };
  miot_mb3_value_t extra;
  report(1, Vendor, vendor_contract::Attribute::TargetRPM,
         fresh(PURIFIER_TARGET_RPM, &extra)
             ? esp_matter_nullable_uint16(static_cast<uint16_t>(extra.number))
             : esp_matter_nullable_uint16(nullable<uint16_t>()));
  report(1, Vendor, vendor_contract::Attribute::FilterDays,
         fresh(PURIFIER_FILTER_DAYS, &extra)
             ? esp_matter_nullable_uint16(static_cast<uint16_t>(extra.number))
             : esp_matter_nullable_uint16(nullable<uint16_t>()));
  report(1, Vendor, vendor_contract::Attribute::Ionizer,
         fresh(PURIFIER_IONIZER, &extra) ? esp_matter_nullable_bool(extra.number != 0)
                                         : esp_matter_nullable_bool(nullable<bool>()));
  matter_binding_poll();
  static bool had_sntp;
  bool sntp = time_sync_sntp_valid();
  if (sntp != had_sntp) {
    had_sntp = sntp;
    if (auto *t = TimeSynchronization::GetClusterInstance()) {
      if (sntp)
        t->OnTimeSyncCompletionFn(TimeSynchronization::TimeSourceEnum::kNonMatterSNTP,
                                  TimeSynchronization::GranularityEnum::kMillisecondsGranularity);
      else if (!time_sync_is_valid())
        t->OnTimeSyncCompletionFn(TimeSynchronization::TimeSourceEnum::kNone,
                                  TimeSynchronization::GranularityEnum::kNoTimeGranularity);
    }
  }
  esp_matter_attr_val_t local_time;
  bool local_valid =
      time_sync_is_valid() &&
      attribute::get_val(0, TimeSynchronization::Id, TimeSynchronization::Attributes::LocalTime::Id,
                         &local_time) == ESP_OK &&
      local_time.val.u64 != UINT64_MAX;
  minute_end_ms = now + (local_valid ? 60000 - local_time.val.u64 / 1000 % 60000 : 0);
  automation.tick(now, local_valid, local_valid ? local_time.val.u64 / 60000000ULL : 0,
                  settings.rules);
#if CONFIG_MCU_MIIO_EXT && PURIFIER_WITH_MB3
  if (!PURIFIER_COMPANION)
    matter_autocurve::tick(local_valid, local_valid ? local_time.val.u64 / 60000000ULL : 0);
#endif
  if (filter.IsConstructed())
    filter.Cluster().update(s.filter_life);
  update_operation(s);
  if (auto *aq = server<AirQualityCluster>(2, AirQuality::Id))
    (void)aq->SetAirQuality(static_cast<AirQuality::AirQualityEnum>(
        s.pm25.valid ? purifier_air_quality_region(s.pm25.value, settings.air_policy) : 0));
  purifier_average_push(&average, static_cast<uint32_t>(now), s.pm25.valid, s.pm25.value);
  float mean, peak;
  bool avg = purifier_average_get(&average, &mean, &peak);
  report(1, Vendor, vendor_contract::Attribute::MeanPM,
         avg ? esp_matter_nullable_float(mean) : esp_matter_nullable_float(nullable<float>()));
  report(1, Vendor, vendor_contract::Attribute::PeakPM,
         avg ? esp_matter_nullable_float(peak) : esp_matter_nullable_float(nullable<float>()));
  auto estimate = matter_features_estimate(s);
  report(1, Vendor, vendor_contract::Attribute::NoiseIndex,
         estimate.valid ? esp_matter_nullable_uint8(estimate.noise_index)
                        : esp_matter_nullable_uint8(nullable<uint8_t>()));
  float pm;
  bool source = matter_binding_pm(&pm);
  report(1, Vendor, vendor_contract::Attribute::ExternalPM,
         source ? esp_matter_nullable_float(pm) : esp_matter_nullable_float(nullable<float>()));
  report(1, Vendor, vendor_contract::Attribute::ExternalAuto,
         esp_matter_bool(automation.external_enabled()));
#if CONFIG_MCU_MIIO_EXT && PURIFIER_WITH_MB3
  // A context switch never overrides the external Auto (docs/AUTO_CURVE.md).
  mcu_port_lock();
  autocurve_link_external(automation.external_enabled());
  mcu_port_unlock();
  autocurve_attrs_t curve;
  if (!PURIFIER_COMPANION && matter_autocurve::attrs(&curve)) {
    using namespace vendor_contract::Attribute;
    report(1, Vendor, CurveDesired, esp_matter_uint8(curve.desired));
    report(1, Vendor, CurveApplied,
           curve.applied == AUTOCURVE_APPLIED_NULL
               ? esp_matter_nullable_uint8(nullable<uint8_t>())
               : esp_matter_nullable_uint8(static_cast<uint8_t>(curve.applied)));
    report(1, Vendor, CurvePending, esp_matter_bool(curve.pending));
    report(1, Vendor, CurveError, esp_matter_uint8(curve.error));
  }
#endif
  report(1, Vendor, vendor_contract::Attribute::AutomationState,
         esp_matter_uint8(static_cast<uint8_t>(automation.diagnostic(now))));
  report(1, Vendor, vendor_contract::Attribute::PowerValid, esp_matter_bool(estimate.valid));
  report(1, Vendor, vendor_contract::Attribute::EnergyCoveredMs,
         esp_matter_uint64(matter_electrical_update(estimate, now)));
}

bool matter_features_reset_preferences() {
  if (!purifier_settings::reset_preferences())
    return false;
  matter_features_manual();
  return true;
}

extern "C" bool matter_features_time_rules(void) { return time_rules.load(); }
extern "C" bool matter_features_time_zone(void) { return time_zone.load(); }
