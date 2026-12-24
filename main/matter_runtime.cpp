#include "matter_bridge.h"
#include "matter_factory.h"
#include "matter_features.h"
#include "matter_lifecycle.h"
#include "matter_storage_guard.h"
#include "purifier_wire.h"
#include "sdkconfig.h"
#if CONFIG_MCU_MIIO_EXT && PURIFIER_WITH_MB3
#include "matter_autocurve.h"
#endif
#if CONFIG_MCU_MIIO_EXT
#include "miot_uart_ext.h"
#endif
#include "matter_vendor.h"
#include "miot_product.h"
#include "purifier_discovery.h"
#include "purifier_settings.h"
#include "vendor_contract.h"
extern "C" {
#include "ble_policy.h"
#include "matter_fan_map.h"
#include "mcu_link.h"
#include "service_report.h"
#include "time_sntp.h"
}
#include "diag_journal.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include <app/clusters/fan-control-server/FanControlCluster.h>
#include <app/clusters/identify-server/IdentifyCluster.h>
#include <app/clusters/mode-select-server/supported-modes-manager.h>
#include <app/clusters/relative-humidity-measurement-server/RelativeHumidityMeasurementCluster.h>
#include <app/clusters/temperature-measurement-server/TemperatureMeasurementCluster.h>
#include <app/server-cluster/ServerClusterInterfaceRegistry.h>
#include <app/server/CommissioningWindowManager.h>
#include <app/server/Server.h>
#include <atomic>
#include <cmath>
#include <credentials/DeviceAttestationCredsProvider.h>
#include <cstdio>
#include <cstring>
#include <esp_matter.h>
#include <esp_matter_data_model_provider.h>
#include <inttypes.h>
#include <platform/CHIPDeviceLayer.h>
#include <platform/ConnectivityManager.h>
#include <platform/ESP32/ESP32FactoryDataProvider.h>
#if CONFIG_BT_NIMBLE_ENABLED
#include <platform/ESP32/BLEManagerImpl.h>
#include <platform/internal/BLEManager.h>
#endif

using namespace esp_matter;
using namespace chip::app;
using namespace chip::app::Clusters;
using chip::Protocols::InteractionModel::Status;
static constexpr uint16_t kPurifier = 1, kAir = 2, kTemperature = 3, kHumidity = 4;
static constexpr uint32_t kVendor = vendor_contract::Cluster;
static const char *TAG = "matter_3h";
static QueueHandle_t snapshots;
static std::atomic<bool> work_pending{false};
static bool applying_feedback;
// Non-nullable Current attributes return unavailable until the provisional RPM model has data.
class FanDelegate final : public FanControl::Delegate {
public:
  Status HandleStep(FanControl::StepDirectionEnum direction, bool wrap, bool lowest_off) override {
#if CONFIG_MCU_MIIO_EXT && PURIFIER_WITH_MB3
    if (!PURIFIER_COMPANION && matter_autocurve::start_busy())
      return Status::Busy;
#endif
    return matter_features_step(static_cast<uint8_t>(direction), wrap, lowest_off) ? Status::Success
                                                                                   : Status::Busy;
  }
};
static FanDelegate fan_delegate;
class ConfirmedFan final : public FanControlCluster {
  bool state_valid = false, current_valid = false;

public:
  explicit ConfirmedFan(const Config &config) : FanControlCluster(config) {}
  DataModel::ActionReturnStatus ReadAttribute(const DataModel::ReadAttributeRequest &request,
                                              AttributeValueEncoder &encoder) override {
    auto id = request.path.mAttributeId;
    if ((id == FanControl::Attributes::SpeedCurrent::Id ||
         id == FanControl::Attributes::PercentCurrent::Id) &&
        !current_valid)
      return Status::Failure;
    if ((id == FanControl::Attributes::FanMode::Id ||
         id == FanControl::Attributes::SpeedSetting::Id ||
         id == FanControl::Attributes::PercentSetting::Id ||
         id == FanControl::Attributes::WindSetting::Id) &&
        !state_valid)
      return Status::Failure;
    return FanControlCluster::ReadAttribute(request, encoder);
  }
  void SetAvailability(bool state, bool current) {
    if (state_valid != state) {
      state_valid = state;
      NotifyAttributeChanged(FanControl::Attributes::FanMode::Id);
      NotifyAttributeChanged(FanControl::Attributes::SpeedSetting::Id);
      NotifyAttributeChanged(FanControl::Attributes::PercentSetting::Id);
      NotifyAttributeChanged(FanControl::Attributes::WindSetting::Id);
    }
    if (current_valid != current) {
      current_valid = current;
      NotifyAttributeChanged(FanControl::Attributes::SpeedCurrent::Id);
      NotifyAttributeChanged(FanControl::Attributes::PercentCurrent::Id);
    }
  }
};
static LazyRegisteredServerCluster<ConfirmedFan> fan_server;
static void fan_init(uint16_t ep) {
  if (!fan_server.IsConstructed()) {
    FanControlCluster::Config config(ep, fan_delegate);
    config.WithFanModeSequence(FanControl::FanModeSequenceEnum::kOffLowMedHighAuto)
        .WithSpeedMax(PURIFIER_LEVELS)
        .WithStep()
        .WithWindSupport(FanControl::WindBitmap::kSleepWind);
    fan_server.Create(config);
  }
  ESP_ERROR_CHECK(data_model::provider::get_instance().registry().Register(
                      fan_server.Registration()) == CHIP_NO_ERROR
                      ? ESP_OK
                      : ESP_FAIL);
}
static void fan_shutdown(uint16_t, ClusterShutdownType type) {
  if (fan_server.IsConstructed()) {
    (void)data_model::provider::get_instance().registry().Unregister(&fan_server.Cluster(), type);
    if (type == ClusterShutdownType::kPermanentRemove)
      fan_server.Destroy();
  }
}
extern bool matter_ota_configure();
extern bool wifi_broker_configure();
extern void matter_ota_apply_failed();

class Modes final : public ModeSelect::SupportedModesManager {
  static constexpr unsigned Most = 5;
  static unsigned count() { return PURIFIER_HAS_MANUAL ? Most : Most - 1; }
  ModeSelect::Structs::ModeOptionStruct::Type modes[Most];

public:
  // At the start of Matter: the model is not known when static objects are built.
  void fill() {
    const char *labels[] = {"Auto", "Sleep", "Favorite", "Preset", "Auto external"};
    for (unsigned i = 0; i < count(); ++i) {
      // Keep the external mode ID stable on products without presets.
      const unsigned id = !PURIFIER_HAS_MANUAL && i == 3 ? 4 : i;
      modes[i].label = chip::CharSpan(labels[id], strlen(labels[id]));
      modes[i].mode = id;
    }
  }
  ModeOptionsProvider getModeOptionsProvider(chip::EndpointId ep) const override {
    if (ep == kPurifier)
      return ModeOptionsProvider(modes, modes + count());
#if CONFIG_MCU_MIIO_EXT && PURIFIER_WITH_MB3
    if (!PURIFIER_COMPANION)
      return matter_autocurve::modes(ep);
#endif
    return ModeOptionsProvider();
  }
  Status
  getModeOptionByMode(chip::EndpointId ep, uint8_t mode,
                      const ModeSelect::Structs::ModeOptionStruct::Type **out) const override {
#if CONFIG_MCU_MIIO_EXT && PURIFIER_WITH_MB3
    if (!PURIFIER_COMPANION && ep != kPurifier)
      return matter_autocurve::mode(ep, mode, out);
#endif
    if (ep != kPurifier || mode > 4 || (!PURIFIER_HAS_MANUAL && mode == 3) || !out)
      return Status::InvalidCommand;
    *out = &modes[mode == 4 ? count() - 1 : mode];
    return Status::Success;
  }
};
static Modes modes;

static esp_err_t command_cb(const ConcreteCommandPath &path, chip::TLV::TLVReader &reader,
                            void *opaque) {
  auto *handler = static_cast<CommandHandler *>(opaque);
  if (!handler)
    return ESP_ERR_INVALID_ARG;
  bool accepted = false;
  Status status = Status::InvalidCommand;
  if (path.mEndpointId != kPurifier) {
    status = Status::UnsupportedEndpoint;
#if CONFIG_MCU_MIIO_EXT && PURIFIER_WITH_MB3
  } else if (!PURIFIER_COMPANION && matter_autocurve::start_busy()) {
    status = Status::Busy;
#endif
  } else if (path.mClusterId == ModeSelect::Id) {
    ModeSelect::Commands::ChangeToMode::DecodableType command;
    if (DataModel::Decode(reader, command) == CHIP_NO_ERROR && command.newMode <= 4) {
      accepted = matter_features_select_mode(command.newMode);
      status = accepted ? Status::Success : Status::Busy;
    }
  } else if (path.mClusterId == OnOff::Id) {
    bool power = path.mCommandId == OnOff::Commands::On::Id;
    CHIP_ERROR decoded = CHIP_ERROR_INVALID_ARGUMENT;
    if (path.mCommandId == OnOff::Commands::On::Id) {
      OnOff::Commands::On::DecodableType command;
      decoded = DataModel::Decode(reader, command);
    } else if (path.mCommandId == OnOff::Commands::Off::Id) {
      OnOff::Commands::Off::DecodableType command;
      decoded = DataModel::Decode(reader, command);
    } else if (path.mCommandId == OnOff::Commands::Toggle::Id) {
      OnOff::Commands::Toggle::DecodableType command;
      decoded = DataModel::Decode(reader, command);
      miot_mb3_value_t value;
      // Check the barrier first: a concurrent GET may otherwise clear it after
      // we copied an obsolete cache entry. All Matter control writers run on CHIP.
      if (!mcu_link_power_readback_ready() || !mcu_link_get(PURIFIER_POWER, &value) ||
          value.reference_ms - value.updated_ms >= 180000u)
        decoded = CHIP_ERROR_INCORRECT_STATE;
      else
        power = value.number == 0;
    }
    if (decoded == CHIP_NO_ERROR) {
      accepted = mcu_link_set_power(power);
      if (accepted)
        matter_features_manual();
      status = accepted ? Status::Success : Status::Busy;
    }
  }
  handler->AddStatus(path, status);
  // Response supplied above; suppress default optimistic writes and duplicate dispatch.
  return ESP_FAIL;
}

static esp_err_t attribute_cb(attribute::callback_type_t type, uint16_t ep, uint32_t cluster_id,
                              uint32_t id, esp_matter_attr_val_t *v, void *) {
#if CONFIG_MCU_MIIO_EXT && PURIFIER_WITH_MB3
  if (!PURIFIER_COMPANION && matter_autocurve::owns(ep))
    return matter_autocurve::attribute(type, ep, cluster_id, id, v);
#endif
  if (type != attribute::PRE_UPDATE || applying_feedback || ep != kPurifier)
    return ESP_OK;
  bool ok = false;
  if (cluster_id == FanControl::Id) {
#if CONFIG_MCU_MIIO_EXT && PURIFIER_WITH_MB3
    if (!PURIFIER_COMPANION && matter_autocurve::start_busy())
      return ESP_ERR_INVALID_STATE;
#endif
    if ((id == FanControl::Attributes::SpeedSetting::Id ||
         id == FanControl::Attributes::PercentSetting::Id) &&
        v->val.u8 == UINT8_MAX)
      return fan_server.IsConstructed() &&
                     fan_server.Cluster().GetFanMode() == FanControl::FanModeEnum::kAuto
                 ? ESP_OK
                 : ESP_ERR_INVALID_ARG;
    if (id == FanControl::Attributes::SpeedSetting::Id)
      ok = v->val.u8 <= PURIFIER_LEVELS && matter_bridge_speed(v->val.u8);
    else if (id == FanControl::Attributes::PercentSetting::Id)
      ok = v->val.u8 <= 100 && matter_bridge_percent(v->val.u8);
    else if (id == FanControl::Attributes::WindSetting::Id) {
      // SleepWind is the MCU's Sleep; cleared while Sleep runs it goes back to Auto.
      uint8_t current =
          fan_server.IsConstructed() ? fan_server.Cluster().GetWindSetting().Raw() : 0;
      switch (fan_wind_write(v->val.u8, current)) {
      case FAN_WIND_REFUSE:
        return ESP_ERR_INVALID_ARG;
      case FAN_WIND_KEEP:
        return ESP_OK;
      case FAN_WIND_SLEEP_MODE:
        ok = matter_features_select_mode(1);
        break;
      case FAN_WIND_AUTO_MODE:
        ok = matter_features_select_mode(0);
        break;
      }
    } else if (id == FanControl::Attributes::FanMode::Id) {
      switch (static_cast<FanControl::FanModeEnum>(v->val.u8)) {
      case FanControl::FanModeEnum::kOff:
        ok = mcu_link_set_power(false);
        break;
      case FanControl::FanModeEnum::kLow:
        ok = matter_bridge_speed(1);
        break;
      case FanControl::FanModeEnum::kMedium:
        ok = matter_bridge_speed((PURIFIER_LEVELS + 1) / 2);
        break;
      case FanControl::FanModeEnum::kHigh:
      case FanControl::FanModeEnum::kOn:
        ok = matter_bridge_speed(PURIFIER_LEVELS);
        break;
      case FanControl::FanModeEnum::kAuto:
#if CONFIG_MCU_MIIO_EXT && PURIFIER_WITH_MB3
        if (auto fan = PURIFIER_COMPANION ? matter_autocurve::FanAuto::Today
                                          : matter_autocurve::fan_auto();
            fan != matter_autocurve::FanAuto::Today) {
          ok = fan == matter_autocurve::FanAuto::Done;
          break;
        }
#endif
        ok = mcu_link_set_power_mode(true, 0);
        break;
      default:
        return ESP_ERR_INVALID_ARG;
      }
    } else
      return ESP_OK;
    if (ok)
      matter_features_manual();
  } else if (cluster_id == kVendor && id >= vendor_contract::Attribute::FullRPM) {
    return matter_features_attribute(id, v);
  } else if (cluster_id == kVendor && (id == vendor_contract::Attribute::ChildLock ||
                                       id == vendor_contract::Attribute::DisplayBrightness)) {
    if (id == vendor_contract::Attribute::ChildLock)
      ok = mcu_link_set_child_lock(v->val.b);
    else
      ok = mcu_link_set_brightness(v->val.u8);
  } else
    return ESP_OK;
  return ok ? ESP_OK : ESP_ERR_INVALID_STATE;
}

template <class T> static T *server(uint16_t ep, uint32_t cluster_id) {
  return static_cast<T *>(
      data_model::provider::get_instance().registry().Get(ConcreteClusterPath(ep, cluster_id)));
}

#if CONFIG_MCU_MIIO_EXT
// Identify on the purifier is the MCU's beep and blinking panel (91:21, main/matter_fan_map.h).
// The MCU does not say what is left: the cluster's own count is followed, from its callbacks and
// from each snapshot, and sent again when a client restarts it.
static struct {
  uint16_t sent;
  int64_t at_us;
  bool effect;
} identify_state;
static void identify_send(uint16_t seconds, bool effect) {
  miot_uart_ext_identify(seconds);
  identify_state = {seconds, esp_timer_get_time(), effect};
}
static void identify_follow() {
  auto *identify = server<IdentifyCluster>(kPurifier, Identify::Id);
  if (!identify)
    return;
  int32_t send = ::identify_follow(
      identify->GetIdentifyTime(), identify_state.sent,
      static_cast<uint32_t>((esp_timer_get_time() - identify_state.at_us) / 1000000),
      identify_state.effect);
  if (send >= 0)
    identify_send(static_cast<uint16_t>(send), false);
}
#endif
static esp_err_t identify_cb(identification::callback_type_t type, uint16_t ep, uint8_t effect,
                             uint8_t, void *) {
#if CONFIG_MCU_MIIO_EXT
  if (ep != kPurifier)
    return ESP_OK;
  if (type == identification::EFFECT)
    identify_send(identify_effect_seconds(effect), true);
  else
    identify_follow();
#else
  (void)type;
  (void)ep;
  (void)effect;
#endif
  return ESP_OK;
}
static void report(uint16_t ep, uint32_t cluster_id, uint32_t id, esp_matter_attr_val_t value) {
  if (attribute::report(ep, cluster_id, id, &value) != ESP_OK)
    ESP_LOGE(TAG, "Report failed: %u/%" PRIu32 "/%" PRIu32, ep, cluster_id, id);
}
// In S3 Sleep runs the night curve and is published as Auto (docs/AUTO_CURVE.md, "FanMode Auto").
static FanControl::FanModeEnum sleep_fan_mode() {
#if CONFIG_MCU_MIIO_EXT && PURIFIER_WITH_MB3
  if (!PURIFIER_COMPANION && matter_autocurve::sleep_is_auto())
    return FanControl::FanModeEnum::kAuto;
#endif
  return FanControl::FanModeEnum::kLow;
}
static void apply_snapshot(intptr_t) {
  purifier_snapshot_t s;
  work_pending.store(false);
  matter_lifecycle_pairing_poll();
  if (xQueueReceive(snapshots, &s, 0) != pdTRUE)
    return;
  applying_feedback = true;
  matter_features_update(s);
  auto estimate = matter_features_estimate(s);
  if (s.power.valid)
    report(kPurifier, OnOff::Id, OnOff::Attributes::OnOff::Id, esp_matter_bool(s.power.value != 0));
  if (s.mode.valid)
    report(kPurifier, ModeSelect::Id, ModeSelect::Attributes::CurrentMode::Id,
           esp_matter_uint8(matter_features_external_enabled() ? 4 : s.mode.value));
  if (auto *fan = server<ConfirmedFan>(kPurifier, FanControl::Id)) {
    if (s.power.valid && !s.power.value)
      fan->SetFanMode(FanControl::FanModeEnum::kOff);
    else if (s.power.valid && s.mode.valid) {
      if (s.mode.value == 0 || matter_features_external_enabled())
        fan->SetFanMode(FanControl::FanModeEnum::kAuto);
      else if (s.mode.value == 1)
        fan->SetFanMode(sleep_fan_mode());
      else if (s.mode.value == 2 && s.favorite.valid)
        fan->SetSpeedSetting(
            DataModel::Nullable<uint8_t>(static_cast<uint8_t>(s.favorite.value) + 1));
    }
    if (!matter_features_external_enabled() && s.power.valid && s.power.value && s.mode.valid &&
        s.mode.value == 3 && s.preset.valid) {
      const FanControl::FanModeEnum preset[] = {FanControl::FanModeEnum::kLow,
                                                FanControl::FanModeEnum::kMedium,
                                                FanControl::FanModeEnum::kHigh};
      fan->SetFanMode(preset[static_cast<unsigned>(s.preset.value) - 1]);
    }
    if (s.power.valid && (!s.power.value || s.mode.valid))
      fan->SetWindSetting(chip::BitMask<FanControl::WindBitmap>(fan_wind_setting(
          s.power.value != 0, s.mode.valid ? static_cast<uint8_t>(s.mode.value) : 0,
          matter_features_external_enabled())));
    // User-approved linear RPM model; vendor attribute 12 marks these values as estimates.
    bool current_valid = estimate.valid;
    fan->SetAvailability(
        s.power.valid &&
            (!s.power.value || (s.mode.valid && (s.mode.value == 0 || s.mode.value == 1 ||
                                                 (s.mode.value == 2 && s.favorite.valid) ||
                                                 (s.mode.value == 3 && s.preset.valid)))),
        current_valid);
    if (current_valid) {
      fan->SetSpeedCurrent(estimate.speed);
      fan->SetPercentCurrent(estimate.percent);
    }
  }
  report(kAir, Pm25ConcentrationMeasurement::Id,
         Pm25ConcentrationMeasurement::Attributes::MeasuredValue::Id,
         s.pm25.valid ? esp_matter_nullable_float(s.pm25.value)
                      : esp_matter_nullable_float(nullable<float>()));
#if CONFIG_MCU_MIIO_EXT
  identify_follow();
#endif
#if CONFIG_MCU_MIIO_EXT
  {
    // PM1 and PM10 (91:10, 91:11), where the sensor and the MCU supply them; a fault of the sensor
    // (91:3) takes them with PM2.5.
    miot_ext_info_t info;
    miot_uart_ext_info(&info);
    report(kPurifier, kVendor, vendor_contract::Attribute::SensorSerial,
           esp_matter_char_str(info.serial, strlen(info.serial)));
    report(kPurifier, kVendor, vendor_contract::Attribute::McuVersion,
           esp_matter_char_str(info.version, strlen(info.version)));
    report(kPurifier, kVendor, vendor_contract::Attribute::SensorType,
           esp_matter_char_str(info.sensor, strlen(info.sensor)));
    report(kPurifier, kVendor, vendor_contract::Attribute::SensorFan,
           info.sensor_fan >= 0 ? esp_matter_nullable_uint16(info.sensor_fan)
                                : esp_matter_nullable_uint16(nullable<uint16_t>()));
    report(kAir, Pm1ConcentrationMeasurement::Id,
           Pm1ConcentrationMeasurement::Attributes::MeasuredValue::Id,
           s.pm25.valid && info.has_pm1 ? esp_matter_nullable_float(static_cast<float>(info.pm1))
                                        : esp_matter_nullable_float(nullable<float>()));
    report(kAir, Pm10ConcentrationMeasurement::Id,
           Pm10ConcentrationMeasurement::Attributes::MeasuredValue::Id,
           s.pm25.valid && info.has_pm10 ? esp_matter_nullable_float(static_cast<float>(info.pm10))
                                         : esp_matter_nullable_float(nullable<float>()));
  }
#endif
#if CONFIG_MCU_MIIO_EXT && PURIFIER_WITH_MB3
  if (!PURIFIER_COMPANION) {
    float average;
    bool fresh = s.pm25.valid && matter_autocurve::pm_average(&average);
    report(kAir, Pm25ConcentrationMeasurement::Id,
           Pm25ConcentrationMeasurement::Attributes::AverageMeasuredValue::Id,
           fresh ? esp_matter_nullable_float(average)
                 : esp_matter_nullable_float(nullable<float>()));
  }
#endif
  if (auto *temp =
          server<TemperatureMeasurementCluster>(kTemperature, TemperatureMeasurement::Id)) {
    DataModel::Nullable<int16_t> value;
    if (s.temperature.valid)
      value.SetNonNull(static_cast<int16_t>(lround(s.temperature.value * 100)));
    if (temp->SetMeasuredValue(value) != CHIP_NO_ERROR)
      ESP_LOGE(TAG, "Temperature report rejected");
  }
  if (auto *rh =
          server<RelativeHumidityMeasurementCluster>(kHumidity, RelativeHumidityMeasurement::Id)) {
    DataModel::Nullable<uint16_t> value;
    if (s.humidity.valid)
      value.SetNonNull(static_cast<uint16_t>(lround(s.humidity.value * 100)));
    if (rh->SetMeasuredValue(value) != CHIP_NO_ERROR)
      ESP_LOGE(TAG, "Humidity report rejected");
  }
  if (s.child_lock.valid)
    report(kPurifier, kVendor, vendor_contract::Attribute::ChildLock,
           esp_matter_bool(s.child_lock.value));
  if (s.brightness.valid)
    report(kPurifier, kVendor, vendor_contract::Attribute::DisplayBrightness,
           esp_matter_uint8(s.brightness.value));
  report(kPurifier, kVendor, vendor_contract::Attribute::FilterLife,
         s.filter_life.valid ? esp_matter_nullable_uint8(s.filter_life.value)
                             : esp_matter_nullable_uint8(nullable<uint8_t>()));
  report(kPurifier, kVendor, vendor_contract::Attribute::FilterHours,
         s.filter_hours.valid ? esp_matter_nullable_uint32(s.filter_hours.value)
                              : esp_matter_nullable_uint32(nullable<uint32_t>()));
  report(kPurifier, kVendor, vendor_contract::Attribute::MotorRPM,
         s.rpm.valid ? esp_matter_nullable_uint16(s.rpm.value)
                     : esp_matter_nullable_uint16(nullable<uint16_t>()));
  report(kPurifier, kVendor, vendor_contract::Attribute::Fault,
         s.fault.valid ? esp_matter_nullable_uint8(s.fault.value)
                       : esp_matter_nullable_uint8(nullable<uint8_t>()));
  report(kPurifier, kVendor, vendor_contract::Attribute::TelemetryValid,
         esp_matter_bool(s.link_ok && s.power.valid && s.mode.valid));
  report(kPurifier, kVendor, vendor_contract::Attribute::EstimateValid,
         esp_matter_bool(estimate.valid));
  applying_feedback = false;
}

extern "C" void matter_runtime_poll() {
  if (!snapshots)
    return;
  purifier_snapshot_t snapshot;
  matter_bridge_snapshot(&snapshot);
  xQueueOverwrite(snapshots, &snapshot);
  if (!work_pending.exchange(true) &&
      chip::DeviceLayer::PlatformMgr().ScheduleWork(apply_snapshot, 0) != CHIP_NO_ERROR)
    work_pending.store(false);
}

static void event_cb(const chip::DeviceLayer::ChipDeviceEvent *event, intptr_t) {
  using namespace chip::DeviceLayer;
  switch (event->Type) {
  case DeviceEventType::kSecureSessionEstablished: // PASE or CASE, after Sigma3
    service_commissioning_report(0);
    break;
  case DeviceEventType::kCommissioningComplete:
    service_commissioning_report(1);
    break;
  case DeviceEventType::kFailSafeTimerExpired:
    service_commissioning_report(2);
    break;
  default:
    break;
  }
  if (event->Type == DeviceEventType::kOtaStateChanged &&
      event->OtaStateChanged.newState == kOtaApplyFailed)
    matter_ota_apply_failed();
  if (event->Type == DeviceEventType::kCommissioningComplete ||
      event->Type == DeviceEventType::kFabricRemoved ||
      event->Type == DeviceEventType::kFailSafeTimerExpired)
    matter_lifecycle_refresh_fabrics();
  switch (event->Type) { // the journal a mounted unit can be asked for (main/diag_journal.h)
  case DeviceEventType::kSecureSessionEstablished:
    // arg: session type (1 PASE, 2 CASE) << 8 | transport, so a PASE that came through is told
    // apart from a controller reconnecting. A PASE that failed shows as started and stopped
    // with no PASE session between (and, where the stack logs, its "Commissioning failed").
    diag_event(DIAG_SESSION, (uint32_t)event->SecureSessionEstablished.SecureSessionType << 8 |
                                 event->SecureSessionEstablished.TransportType);
    break;
  case DeviceEventType::kCommissioningSessionStarted:
    diag_event(DIAG_PASE_STARTED, 0);
    break;
  case DeviceEventType::kCommissioningSessionStopped:
    diag_event(DIAG_PASE_STOPPED, 0);
    break;
  case DeviceEventType::kFailSafeTimerExpired:
    diag_event(DIAG_FAIL_SAFE_EXPIRED, 0);
    break;
  case DeviceEventType::kCommissioningComplete:
    diag_event(DIAG_COMMISSIONED, chip::Server::GetInstance().GetFabricTable().FabricCount());
    break;
  case DeviceEventType::kFabricRemoved:
    diag_event(DIAG_FABRIC_REMOVED, chip::Server::GetInstance().GetFabricTable().FabricCount());
    break;
  default:
    break;
  }
  if (event->Type == DeviceEventType::kWiFiConnectivityChange ||
      event->Type == DeviceEventType::kCommissioningComplete ||
      event->Type == DeviceEventType::kFabricRemoved) {
    // Local Matter fabric + Wi-Fi maps to the MCU's legacy online indicator, not Xiaomi cloud
    // login.
    bool connected = ConnectivityMgr().IsWiFiStationConnected();
    bool commissioned = chip::Server::GetInstance().GetFabricTable().FabricCount() != 0;
    const char *state = connected ? (commissioned ? "cloud" : "local")
                        : ConnectivityMgr().IsWiFiStationProvisioned() ? "offline"
                                                                       : "unprov";
    static const char *said;
    if (said != state) { // the MCU's network indicator, said once per change
      ESP_LOGI("matter_3h", "Network state to the MCU: %s", state);
      diag_event(DIAG_NETWORK_STATE, (uint32_t)(state[0] == 'u'   ? 0
                                                : state[0] == 'o' ? 2
                                                : state[0] == 'l' ? 3
                                                                  : 4));
      said = state;
    }
    mcu_link_set_network(state);
  }
  if (event->Type == DeviceEventType::kFabricRemoved &&
      chip::Server::GetInstance().GetFabricTable().FabricCount() == 0) {
    auto &window = chip::Server::GetInstance().GetCommissioningWindowManager();
    if (!window.IsCommissioningWindowOpen())
      (void)window.OpenBasicCommissioningWindow(chip::System::Clock::Seconds16(300),
                                                chip::CommissioningWindowAdvertisement::kDnssdOnly);
  }
}

// Use the public setup discriminator for both transports. It remains constant
// until the commissioning record is renewed. Basic Information is unrelated.
char purifier_discovery_name[sizeof(purifier_discovery_name)];
static void prepare_discovery() {
  static_assert(CONFIG_DEVICE_TYPE == ESP_MATTER_AIR_PURIFIER_DEVICE_TYPE_ID);
  chip::DeviceLayer::ESP32FactoryDataProvider provider;
  uint16_t discriminator;
  // The longest name, "Xiaomi Smart Purifier 4", leaves room for the discriminator.
  strlcpy(purifier_discovery_name, MIOT_PRODUCT_NAME, sizeof(purifier_discovery_name) - 5);
  const size_t prefix = strlen(purifier_discovery_name);
  if (provider.GetSetupDiscriminator(discriminator) == CHIP_NO_ERROR && discriminator <= 4095)
    snprintf(purifier_discovery_name + prefix, sizeof(purifier_discovery_name) - prefix, "-%04u",
             static_cast<unsigned>(discriminator));
#if CONFIG_BT_NIMBLE_ENABLED
  // Complete Local Name in the scan response leaves the Matter service data intact.
  static_assert(sizeof(purifier_discovery_name) + 1 <= 31);
  const size_t length = strlen(purifier_discovery_name);
  uint8_t response[sizeof(purifier_discovery_name) + 1];
  response[0] = static_cast<uint8_t>(length + 1);
  response[1] = 0x09;
  memcpy(response + 2, purifier_discovery_name, length);
  if (chip::DeviceLayer::Internal::BLEMgrImpl().ConfigureScanResponseData(
          chip::ByteSpan(response, length + 2)) != CHIP_NO_ERROR)
    ESP_LOGW(TAG, "BLE scan response name unavailable");
#endif
}

extern "C" bool matter_runtime_start() {
  if (!matter_factory_ready())
    return false;
  modes.fill();
  prepare_discovery();
  node::config_t root;
  node_t *node = node::create(&root, attribute_cb, identify_cb);
  if (!node)
    return false;
  // SerialNumber (optional): its value is the factory record's serial-num (the station MAC,
  // main/matter_factory.cpp), read by the server from the instance info provider. Without the
  // attribute an iPhone's read during commissioning was answered "unsupported".
  if (!cluster::basic_information::attribute::create_serial_number(
          cluster::get(endpoint::get(node, 0), chip::app::Clusters::BasicInformation::Id), nullptr,
          0))
    return false;
  if (!wifi_broker_configure())
    return false;
  endpoint::air_purifier::config_t purifier;
  purifier.fan_control.fan_mode_sequence =
      static_cast<uint8_t>(FanControl::FanModeSequenceEnum::kOffLowMedHighAuto);
  auto *ep = endpoint::air_purifier::create(node, &purifier, ENDPOINT_FLAG_NONE, nullptr);
  if (!ep || endpoint::get_id(ep) != kPurifier)
    return false;
  auto *fan = cluster::get(ep, FanControl::Id);
  if (cluster::set_init_and_shutdown_callbacks(fan, fan_init, fan_shutdown) != ESP_OK)
    return false;
  cluster::fan_control::feature::multi_speed::config_t multi;
  multi.speed_max = PURIFIER_LEVELS;
  if (cluster::fan_control::feature::multi_speed::add(fan, &multi) != ESP_OK ||
      cluster::fan_control::feature::fan_auto::add(fan) != ESP_OK ||
      cluster::fan_control::feature::step::add(fan) != ESP_OK)
    return false;
  cluster::fan_control::feature::wind::config_t wind;
  wind.wind_support = FAN_WIND_SLEEP;
  if (cluster::fan_control::feature::wind::add(fan, &wind) != ESP_OK)
    return false;
  cluster::on_off::config_t onoff;
  auto *onoff_cluster = cluster::on_off::create(ep, &onoff, CLUSTER_FLAG_SERVER);
  if (!onoff_cluster || !cluster::on_off::command::create_on(onoff_cluster) ||
      !cluster::on_off::command::create_toggle(onoff_cluster))
    return false;
  for (uint32_t id :
       {OnOff::Commands::Off::Id, OnOff::Commands::On::Id, OnOff::Commands::Toggle::Id})
    command::set_user_callback(command::get(kPurifier, OnOff::Id, id), command_cb);
  cluster::mode_select::config_t mode;
  strcpy(mode.description, "Purifier mode");
  mode.delegate = &modes;
  if (!cluster::mode_select::create(ep, &mode, CLUSTER_FLAG_SERVER))
    return false;
  command::set_user_callback(
      command::get(kPurifier, ModeSelect::Id, ModeSelect::Commands::ChangeToMode::Id), command_cb);
  if (!purifier_settings::init())
    return false;
  if (!matter_vendor_init(ep, purifier_settings::get()))
    return false;
  endpoint::air_quality_sensor::config_t air;
  ep = endpoint::air_quality_sensor::create(node, &air, ENDPOINT_FLAG_NONE, nullptr);
  if (!ep || endpoint::get_id(ep) != kAir)
    return false;
  cluster::pm25_concentration_measurement::config_t pm;
  pm.feature_flags = cluster::concentration_measurement::feature::numeric_measurement::get_id();
  pm.features.numeric_measurement.measured_value = nullptr;
  pm.features.numeric_measurement.min_measured_value = 0.0f;
  pm.features.numeric_measurement.max_measured_value = PURIFIER_PM_MAX;
  pm.features.numeric_measurement.measurement_unit = 4; // ug/m3
  auto *pm_cluster = cluster::pm25_concentration_measurement::create(ep, &pm, CLUSTER_FLAG_SERVER);
  if (!pm_cluster)
    return false;
  // On every model: null while the sensor or the MCU supplies no reading.
  auto numeric = [&pm](auto &config) {
    config.feature_flags = pm.feature_flags;
    config.features.numeric_measurement.measured_value = nullptr;
    config.features.numeric_measurement.min_measured_value = 0.0f;
    config.features.numeric_measurement.max_measured_value = PURIFIER_PM_MAX;
    config.features.numeric_measurement.measurement_unit = 4; // ug/m3
  };
  cluster::pm1_concentration_measurement::config_t pm1;
  numeric(pm1);
  cluster::pm10_concentration_measurement::config_t pm10;
  numeric(pm10);
  if (!cluster::pm1_concentration_measurement::create(ep, &pm1, CLUSTER_FLAG_SERVER) ||
      !cluster::pm10_concentration_measurement::create(ep, &pm10, CLUSTER_FLAG_SERVER))
    return false;
#if CONFIG_MCU_MIIO_EXT && PURIFIER_WITH_MB3
  // The MCU's 60 s mean (docs/AUTO_CURVE.md, "Information"); null until a fresh CurveState.
  cluster::concentration_measurement::feature::average_measurement::config_t average;
  average.average_measured_value_window = 60;
  if (!PURIFIER_COMPANION && cluster::concentration_measurement::feature::average_measurement::add(
                                 pm_cluster, &average) != ESP_OK)
    return false;
#endif
  endpoint::temperature_sensor::config_t temperature;
  temperature.temperature_measurement.measured_value = nullptr;
  temperature.temperature_measurement.min_measured_value = -4000;
  temperature.temperature_measurement.max_measured_value = 12500;
  ep = endpoint::temperature_sensor::create(node, &temperature, ENDPOINT_FLAG_NONE, nullptr);
  if (!ep || endpoint::get_id(ep) != kTemperature)
    return false;
  endpoint::humidity_sensor::config_t humidity;
  humidity.relative_humidity_measurement.measured_value = nullptr;
  humidity.relative_humidity_measurement.min_measured_value = uint16_t{0};
  humidity.relative_humidity_measurement.max_measured_value = 10000;
  ep = endpoint::humidity_sensor::create(node, &humidity, ENDPOINT_FLAG_NONE, nullptr);
  if (!ep || endpoint::get_id(ep) != kHumidity)
    return false;
  if (!matter_features_init(node))
    return false;
#if CONFIG_MCU_MIIO_EXT && PURIFIER_WITH_MB3
  // Endpoints 6 to 12, the Auto curve profiles: after 5, before the start.
  if (!PURIFIER_COMPANION && !matter_autocurve::create(node))
    return false;
#endif
  snapshots = xQueueCreate(1, sizeof(purifier_snapshot_t));
  if (!snapshots || !matter_ota_configure())
    return false;
  // A store found below its reserve still starts; docs/STORAGE_MAP.md says what frees room.
  auto store = matter_storage_prepare_start();
  if (store != MATTER_STORAGE_HEALTHY)
    ESP_LOGE(TAG, "Storage below reserve (%d)", static_cast<int>(store));
  if (esp_matter::start(event_cb) != ESP_OK)
    return false;
  ble_policy_release(); // Bluetooth LE left off: its memory goes to the heap

#if CONFIG_MCU_MIIO_EXT && PURIFIER_WITH_MB3
  if (!PURIFIER_COMPANION)
    matter_autocurve::started();
#endif
  // Until this has run the storage rule reserves for the largest number of fabrics.
  (void)chip::DeviceLayer::PlatformMgr().ScheduleWork(
      [](intptr_t) { matter_lifecycle_refresh_fabrics(); }, 0);
  return true;
}
