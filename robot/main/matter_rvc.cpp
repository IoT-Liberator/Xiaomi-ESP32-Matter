#include "matter_rvc.h"

#include "ble_policy.h"
#include "miot_product.h"
#include "robot_link.h"
#include "rvc_discovery.h"
#include "rvc_model.h"
#include "rvc_watchdog.h"
#include "sdkconfig.h"
#if CONFIG_ENABLE_OTA_REQUESTOR && !RVC_BENCH_J1
#include "rvc_ota.h"
#endif
#if RVC_BENCH_J1
#include "rvc_station.h"
#else
#include "matter_lan_token.h"
#include "matter_storage_guard.h"
#include "wifi_broker_platform.h"
#endif

#include "rvc_console.h"
#include <app/clusters/mode-base-server/mode-base-server.h>
#include <app/clusters/operational-state-server/operational-state-server.h>
#include <app/server/CommissioningWindowManager.h>
#include <app/server/Server.h>
#include <esp_matter.h>
#include <esp_matter_delegate_callbacks.h>
#include <esp_timer.h>
#include <lib/support/logging/CHIPLogging.h>
#if RVC_BENCH_J1
#include <crypto/CHIPCryptoPAL.h>
#include <driver/uart.h>
#include <esp_netif.h>
#include <esp_rom_crc.h>
#include <esp_wifi.h>
#include <hal/uart_ll.h>
#include <platform/KeyValueStoreManager.h>
#endif
#include <platform/CHIPDeviceLayer.h>
#if CONFIG_BT_NIMBLE_ENABLED
#include <platform/ESP32/BLEManagerImpl.h>
#include <platform/internal/BLEManager.h>
#endif

#include <algorithm>
#include <atomic>
#include <cstring>
#include <string_view>

using namespace esp_matter;
using namespace chip::app::Clusters;
using chip::Protocols::InteractionModel::Status;

#if !RVC_BENCH_J1
// Installs the shared ESP32 Network Commissioning driver on endpoint zero.
extern bool wifi_broker_configure();
#endif

#if RVC_BENCH_J1
// The isolated station harness retains BLE throughout the session.
extern "C" bool ble_policy_off(void) { return false; }
#endif

namespace {

#if !RVC_BENCH_J1
std::atomic<bool> commissioned, window_open;
#endif
constexpr uint16_t kRvc = 1;

/* The state the clusters show, owned by the CHIP thread (or a holder of the stack lock). */
struct Shared {
  rvc_miot_t miot{};
  rvc_view_t view{};
  rvc_task_t task{};
  bool mop = false;
  bool started = false;
} shared;

uint32_t now_s() { return static_cast<uint32_t>(esp_timer_get_time() / 1000000); }

/* A command's requests go to the MCU; the clusters follow the MCU's next answer. Polls come
 * fast for a while after any command, so the change shows within about two seconds. */
volatile uint32_t poll_soon_until_s;
bool send(const rvc_plan_t &plan) {
  if (!robot_link_send(&plan))
    return false;
  if (plan.count)
    poll_soon_until_s = now_s() + 20;
  return true;
}

void copy_label(const char *text, chip::MutableCharSpan &label) {
  (void)chip::CopyCharSpanToMutableCharSpan(chip::CharSpan::fromCharString(text), label);
}

CHIP_ERROR copy_tags(const rvc_mode_info_t *info,
                     chip::app::DataModel::List<detail::Structs::ModeTagStruct::Type> &tags) {
  if (tags.size() < info->tag_count)
    return CHIP_ERROR_INVALID_ARGUMENT;
  for (uint8_t i = 0; i < info->tag_count; ++i) {
    tags[i] = {};
    tags[i].value = info->tags[i];
  }
  tags.reduce_size(info->tag_count);
  return CHIP_NO_ERROR;
}

const char *error_detail(const rvc_miot_t &miot) {
  return (miot.have & RVC_HAVE_FAULT) && miot.fault ? rvc_fault_label(miot.fault)
                                                    : "Cause not reported";
}

class RunModes : public ModeBase::Delegate {
public:
  CHIP_ERROR Init() override { return CHIP_NO_ERROR; }
  CHIP_ERROR GetModeLabelByIndex(uint8_t index, chip::MutableCharSpan &label) override {
    const rvc_mode_info_t *info = rvc_run_mode_info(index);
    if (!info)
      return CHIP_ERROR_PROVIDER_LIST_EXHAUSTED;
    copy_label(info->label, label);
    return CHIP_NO_ERROR;
  }
  CHIP_ERROR GetModeValueByIndex(uint8_t index, uint8_t &value) override {
    if (index >= RVC_RUN_COUNT)
      return CHIP_ERROR_PROVIDER_LIST_EXHAUSTED;
    value = index;
    return CHIP_NO_ERROR;
  }
  CHIP_ERROR GetModeTagsByIndex(
      uint8_t index,
      chip::app::DataModel::List<detail::Structs::ModeTagStruct::Type> &tags) override {
    const rvc_mode_info_t *info = rvc_run_mode_info(index);
    return info ? copy_tags(info, tags) : CHIP_ERROR_PROVIDER_LIST_EXHAUSTED;
  }
  void HandleChangeToMode(uint8_t mode,
                          ModeBase::Commands::ChangeToModeResponse::Type &response) override {
    rvc_plan_t plan = rvc_plan_run_mode(&shared.miot, &shared.view, mode);
    response.status = plan.mode_status;
    if (plan.mode_status != RVC_MODE_SUCCESS) {
      response.statusText.SetValue(chip::CharSpan::fromCharString(
          plan.mode_status == RVC_MODE_INVALID_IN_MODE ? "Stop the current clean first"
                                                       : error_detail(shared.miot)));
      return;
    }
    if (!send(plan))
      response.status = RVC_MODE_GENERIC_FAILURE;
  }
  ModeBase::Instance *instance() { return GetInstance(); }
} run_modes;

class CleanModes : public ModeBase::Delegate {
public:
  CHIP_ERROR Init() override { return CHIP_NO_ERROR; }
  CHIP_ERROR GetModeLabelByIndex(uint8_t index, chip::MutableCharSpan &label) override {
    const rvc_mode_info_t *info = rvc_clean_mode_info(index, shared.mop);
    if (!info)
      return CHIP_ERROR_PROVIDER_LIST_EXHAUSTED;
    copy_label(info->label, label);
    return CHIP_NO_ERROR;
  }
  CHIP_ERROR GetModeValueByIndex(uint8_t index, uint8_t &value) override {
    if (index >= RVC_CLEAN_COUNT)
      return CHIP_ERROR_PROVIDER_LIST_EXHAUSTED;
    value = index;
    return CHIP_NO_ERROR;
  }
  CHIP_ERROR GetModeTagsByIndex(
      uint8_t index,
      chip::app::DataModel::List<detail::Structs::ModeTagStruct::Type> &tags) override {
    const rvc_mode_info_t *info = rvc_clean_mode_info(index, shared.mop);
    return info ? copy_tags(info, tags) : CHIP_ERROR_PROVIDER_LIST_EXHAUSTED;
  }
  void HandleChangeToMode(uint8_t mode,
                          ModeBase::Commands::ChangeToModeResponse::Type &response) override {
    rvc_plan_t plan = rvc_plan_clean_mode(&shared.view, mode);
    response.status = plan.mode_status;
    if (plan.mode_status != RVC_MODE_SUCCESS) {
      response.statusText.SetValue(
          chip::CharSpan::fromCharString("Change suction while docked or stopped"));
      return;
    }
    if (!send(plan))
      response.status = RVC_MODE_GENERIC_FAILURE;
  }
  ModeBase::Instance *instance() { return GetInstance(); }
} clean_modes;

class OperationalStates : public RvcOperationalState::Delegate {
public:
  chip::app::DataModel::Nullable<uint32_t> GetCountdownTime() override {
    return chip::app::DataModel::NullNullable;
  }
  CHIP_ERROR GetOperationalStateAtIndex(size_t index,
                                        OperationalState::GenericOperationalState &state) override {
    if (index >= RVC_OP_STATE_COUNT)
      return CHIP_ERROR_NOT_FOUND;
    state.Set(rvc_op_state_at(index));
    return CHIP_NO_ERROR;
  }
  CHIP_ERROR GetOperationalPhaseAtIndex(size_t, chip::MutableCharSpan &) override {
    return CHIP_ERROR_NOT_FOUND;
  }
  void HandlePauseStateCallback(OperationalState::GenericOperationalError &err) override {
    answer(rvc_plan_pause(&shared.view), err);
  }
  void HandleResumeStateCallback(OperationalState::GenericOperationalError &err) override {
    answer(rvc_plan_resume(&shared.view), err);
  }
  void HandleGoHomeCommandCallback(OperationalState::GenericOperationalError &err) override {
    answer(rvc_plan_go_home(&shared.view), err);
  }
  OperationalState::Instance *instance() { return GetInstance(); }

private:
  static void answer(const rvc_plan_t &plan, OperationalState::GenericOperationalError &err) {
    if (plan.op_error) {
      err.Set(plan.op_error);
      return;
    }
    err.Set(send(plan) ? RVC_ERR_NONE : RVC_ERR_UNABLE_TO_COMPLETE);
  }
} op_states;

esp_err_t identify_cb(identification::callback_type_t type, uint16_t endpoint, uint8_t, uint8_t,
                      void *) {
  if (type == identification::callback_type_t::START && endpoint == kRvc) {
    rvc_plan_t plan = rvc_plan_identify();
    if (!send(plan))
      return ESP_FAIL;
  }
  return ESP_OK;
}

esp_err_t attribute_cb(attribute::callback_type_t, uint16_t, uint32_t, uint32_t,
                       esp_matter_attr_val_t *, void *) {
  return ESP_OK;
}

#if RVC_BENCH_J1
/* The ESP driver stays RAM-only. Its default Matter driver only saves a
 * fail-safe backup. Keep the committed station in one Matter KVS record,
 * alongside the fabric data, so the SDK's factory reset clears it too. */
constexpr char kStationKey[] = "rvc-sta-v1";
struct StationProfile {
  uint8_t ssid[sizeof(wifi_sta_config_t::ssid)]{};
  uint8_t pass[sizeof(wifi_sta_config_t::password)]{};
  ~StationProfile() {
    chip::Crypto::ClearSecretData(ssid);
    chip::Crypto::ClearSecretData(pass);
  }
};

rvc::StationSetup setup;

// Only the two fields carried by the J1 protocol belong to this transaction.
// Use bounded lengths even when a 32-byte SSID or 64-byte PSK fills its field.
struct LocalNetwork {
  wifi_broker::State state{};
  ~LocalNetwork() { wifi_broker::Wipe(&state, sizeof(state)); }
  void take(const wifi_sta_config_t &sta) {
    auto &w = state.wifi;
    w.ssid_size = strnlen(reinterpret_cast<const char *>(sta.ssid), sizeof(sta.ssid));
    w.password_size = strnlen(reinterpret_cast<const char *>(sta.password), sizeof(sta.password));
    memcpy(w.ssid.data(), sta.ssid, w.ssid_size);
    memcpy(w.password.data(), sta.password, w.password_size);
  }
  bool read() {
    wifi_config_t cfg{};
    bool good = esp_wifi_get_config(WIFI_IF_STA, &cfg) == ESP_OK;
    if (good)
      take(cfg.sta);
    chip::Crypto::ClearSecretData(reinterpret_cast<uint8_t *>(&cfg), sizeof(cfg));
    return good;
  }
};

/* One local frame at most, available on J1 only with no saved station or fabric.
 * UART0 is the ROM console. Read its hardware FIFO under the CHIP lock without
 * installing a second driver, using stdio, changing pin routing or echoing RX.
 * UART1 belongs to MIIO. The ESP32 FIFO can hold the full 106-byte request. */
struct BenchProvision {
  bool enabled = false;
  bool ready = false;
  bool session = false;
  bool pending_window = false;
  uint8_t bytes[6 + sizeof(wifi_sta_config_t::ssid) + sizeof(wifi_sta_config_t::password) + 4]{};
  size_t used = 0;

  void reset_frame() {
    chip::Crypto::ClearSecretData(bytes);
    used = 0;
  }

  void reject() {
    reset_frame();
    RVC_LOG(W, "RVC-B9 uart_rejected");
  }

  bool apply_station() {
    wifi_config_t cfg{};
    memcpy(cfg.sta.ssid, bytes + 6, bytes[4]);
    memcpy(cfg.sta.password, bytes + 6 + bytes[4], bytes[5]);
    reset_frame();
#ifdef CONFIG_WIFI_SCAN_ALL_CHANNEL_MODE
    cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    cfg.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
#endif
    LocalNetwork requested;
    requested.take(cfg.sta);
    bool began = setup.Begin(requested.state);
    bool applied = began && esp_wifi_set_config(WIFI_IF_STA, &cfg) == ESP_OK;
    chip::Crypto::ClearSecretData(reinterpret_cast<uint8_t *>(&cfg), sizeof(cfg));
    if (!applied) {
      if (began)
        setup.Clear();
      return false;
    }
    enabled = false;
    LocalNetwork actual;
    using namespace chip::DeviceLayer;
    pending_window = actual.read() && setup.Applied(actual.state) &&
                     ConnectivityMgr().SetWiFiStationMode(
                         ConnectivityManager::kWiFiStationMode_Enabled) == CHIP_NO_ERROR;
    if (!pending_window) {
      // Admission requires an empty station. Undo only this RAM-only staging.
      enabled = esp_wifi_set_config(WIFI_IF_STA, &cfg) == ESP_OK;
      if (enabled)
        setup.Clear();
    }
    return pending_window;
  }

  void poll() {
    using namespace chip::DeviceLayer;
    if (!enabled)
      return;
    auto &server = chip::Server::GetInstance();
    if (server.GetFabricTable().FabricCount() || ConnectivityMgr().IsWiFiStationProvisioned() ||
        session || !server.GetFailSafeContext().IsFailSafeFullyDisarmed() ||
        uart_is_driver_installed(UART_NUM_0)) {
      enabled = false;
      reset_frame();
      return;
    }
    auto *uart = UART_LL_GET_HW(UART_NUM_0);
    if (!ready) {
      uart_ll_rxfifo_rst(uart);
      ready = true;
      RVC_LOG(I, "RVC-B9 uart_ready");
      return;
    }
    size_t count = uart_ll_get_rxfifo_len(uart);
    if (!count) {
      if (used)
        reject(); // Drop an incomplete request after a full idle polling interval.
      return;
    }
    if (count > sizeof(bytes) - used) {
      uart_ll_rxfifo_rst(uart);
      reject();
      return;
    }
    uart_ll_read_rxfifo(uart, bytes + used, count);
    used += count;
    if (used < 6)
      return;
    if (memcmp(bytes, "RVC4", 4) || !bytes[4] || bytes[4] > sizeof(wifi_sta_config_t::ssid) ||
        bytes[5] > sizeof(wifi_sta_config_t::password)) {
      reject();
      return;
    }
    size_t n = 6 + bytes[4] + bytes[5];
    if (used < n + 4)
      return;
    uint32_t crc;
    memcpy(&crc, bytes + n, sizeof(crc)); // ESP32 and wire use little-endian CRC32.
    if (used != n + 4 || crc != esp_rom_crc32_le(0, bytes, n) ||
        memchr(bytes + 6, 0, bytes[4] + bytes[5]) || !apply_station()) {
      reject();
      return;
    }
    RVC_LOG(I, "RVC-B9 uart_accepted");
  }

  static bool station_addressed() {
    auto *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (!sta || !esp_netif_is_netif_up(sta))
      return false;
    esp_netif_ip_info_t ip4{};
    esp_ip6_addr_t ip6{};
    return (esp_netif_get_ip_info(sta, &ip4) == ESP_OK && ip4.ip.addr) ||
           esp_netif_get_ip6_linklocal(sta, &ip6) == ESP_OK ||
           esp_netif_get_ip6_global(sta, &ip6) == ESP_OK;
  }

  void on_link(bool connected) {
    setup.Link(connected);
    // IP notification can precede CHIP's station link notification. Consult
    // the current STA only. Never latch a prior interface's address event.
    if (connected)
      on_ip();
  }

  void on_ip() {
    if (!setup.Active() || !station_addressed() || !setup.Addressed() || !pending_window)
      return;
    auto &server = chip::Server::GetInstance();
    if (server.GetFabricTable().FabricCount() || session ||
        !server.GetFailSafeContext().IsFailSafeFullyDisarmed())
      return;
    // esp-matter already refreshes DNS-SD on IP assignment. Preserve BLE
    // when the original all-transports window is still open.
    auto &window = server.GetCommissioningWindowManager();
    bool open = window.IsCommissioningWindowOpen() ||
                window.OpenBasicCommissioningWindow(
                    chip::System::Clock::Seconds32(CHIP_DEVICE_CONFIG_DISCOVERY_TIMEOUT_SECS),
                    chip::CommissioningWindowAdvertisement::kDnssdOnly) == CHIP_NO_ERROR;
    pending_window = !open;
    RVC_LOG(I, "RVC-B9 dnssd_window=%d", open);
  }
} local;

bool restore_station() {
  StationProfile profile;
  size_t size = 0;
  auto result = chip::DeviceLayer::PersistedStorage::KeyValueStoreMgr().Get(kStationKey, &profile,
                                                                            sizeof(profile), &size);
  if (result == CHIP_ERROR_PERSISTED_STORAGE_VALUE_NOT_FOUND) {
    local.enabled = true;
    RVC_LOG(I, "RVC-B9 station_empty");
    return true;
  }
  if (result != CHIP_NO_ERROR || size != sizeof(profile))
    return false;

  wifi_config_t cfg{};
  memcpy(cfg.sta.ssid, profile.ssid, sizeof(profile.ssid));
  memcpy(cfg.sta.password, profile.pass, sizeof(profile.pass));
#ifdef CONFIG_WIFI_SCAN_ALL_CHANNEL_MODE
  cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
  cfg.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
#endif
  esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
  chip::Crypto::ClearSecretData(reinterpret_cast<uint8_t *>(&cfg), sizeof(cfg));
  if (err == ESP_OK)
    RVC_LOG(I, "RVC-B9 station_restored");
  return err == ESP_OK;
}

void bench_event(const chip::DeviceLayer::ChipDeviceEvent &event) {
  using namespace chip::DeviceLayer;
  switch (event.Type) {
  case DeviceEventType::kCommissioningSessionStarted:
    local.session = true;
    local.enabled = false;
    local.reset_frame();
    break;
  case DeviceEventType::kCommissioningSessionStopped:
    local.session = false;
    break;
  case DeviceEventType::kWiFiConnectivityChange:
    local.on_link(event.WiFiConnectivityChange.Result == kConnectivity_Established);
    break;
  case DeviceEventType::kInterfaceIpAddressChanged:
    if (event.InterfaceIpAddressChanged.Type == InterfaceIpChangeType::kIpV4_Assigned ||
        event.InterfaceIpAddressChanged.Type == InterfaceIpChangeType::kIpV6_Assigned)
      local.on_ip();
    break;
  default:
    break;
  }
}
#endif

void report_event(const chip::DeviceLayer::ChipDeviceEvent &event) {
  using namespace chip::DeviceLayer;
  switch (event.Type) {
  case DeviceEventType::kCHIPoBLEAdvertisingChange:
    RVC_LOG(I, "RVC-B9 ble_advertising=%d",
            event.CHIPoBLEAdvertisingChange.Result == kActivity_Started);
    break;
  case DeviceEventType::kWiFiConnectivityChange:
    RVC_LOG(I, "RVC-B9 sta_connected=%d",
            event.WiFiConnectivityChange.Result == kConnectivity_Established);
    break;
  case DeviceEventType::kInterfaceIpAddressChanged:
    if (event.InterfaceIpAddressChanged.Type == InterfaceIpChangeType::kIpV4_Assigned)
      RVC_LOG(I, "RVC-B9 got_ipv4");
    if (event.InterfaceIpAddressChanged.Type == InterfaceIpChangeType::kIpV6_Assigned)
      RVC_LOG(I, "RVC-B9 got_ipv6");
    break;
  case DeviceEventType::kFabricCommitted:
    RVC_LOG(I, "RVC-B9 fabric_committed");
    break;
  case DeviceEventType::kCommissioningComplete:
    RVC_LOG(I, "RVC-B9 commissioning_complete");
    break;
  default:
    break;
  }
}

/* A Matter fabric is not a Xiaomi cloud connection. */
void event_cb(const chip::DeviceLayer::ChipDeviceEvent *event, intptr_t) {
  using namespace chip::DeviceLayer;
#if CONFIG_ENABLE_OTA_REQUESTOR && !RVC_BENCH_J1
  if (event->Type == DeviceEventType::kOtaStateChanged) {
    const auto state = event->OtaStateChanged.newState;
    if (state == kOtaDownloadComplete || state == kOtaDownloadFailed)
      rvc_ota_image_checked(state == kOtaDownloadComplete);
    else if (state == kOtaApplyFailed)
      rvc_ota_apply_failed();
  }
#endif
#if RVC_BENCH_J1
  bench_event(*event);
#else
  if (event->Type == DeviceEventType::kFabricCommitted ||
      event->Type == DeviceEventType::kFabricRemoved) {
    const auto count = chip::Server::GetInstance().GetFabricTable().FabricCount();
    matter_storage_set_fabrics(count);
    wifi_broker_rvc_fabrics_changed(event->Type == DeviceEventType::kFabricCommitted, count);
  }
#endif
  report_event(*event);
  if (event->Type != DeviceEventType::kWiFiConnectivityChange &&
      event->Type != DeviceEventType::kCommissioningComplete &&
      event->Type != DeviceEventType::kFabricRemoved)
    return;
  (void)robot_link_set_network(robot_link_network_state(
      ConnectivityMgr().IsWiFiStationConnected(), ConnectivityMgr().IsWiFiStationProvisioned()));
}

void update_u8(uint32_t cluster, uint32_t attribute_id, esp_matter_attr_val_t value) {
  (void)attribute::update(kRvc, cluster, attribute_id, &value);
}

/* Under the CHIP stack lock. */
void apply(const rvc_miot_t &miot) {
  rvc_transition_t transition;
  auto *op = op_states.instance();
  uint8_t previous = op ? op->GetCurrentOperationalState() : static_cast<uint8_t>(RVC_OP_STOPPED);
  shared.miot = miot;
  shared.view = rvc_view(&miot, &shared.task, previous, now_s(), &transition);

  if (op) {
    if (transition.error_raised) {
      OperationalState::GenericOperationalError error(shared.view.error);
      error.Set(shared.view.error, chip::NullOptional,
                chip::MakeOptional(chip::CharSpan::fromCharString(error_detail(miot))));
      op->OnOperationalErrorDetected(error);
    } else if (shared.view.op_state != previous && shared.view.op_state != RVC_OP_ERROR) {
      (void)op->SetOperationalState(shared.view.op_state);
    }
    if (transition.completed)
      op->OnOperationCompletionDetected(
          transition.error,
          chip::MakeOptional(chip::app::DataModel::MakeNullable(transition.total_s)),
          chip::MakeOptional(chip::app::DataModel::MakeNullable(transition.paused_s)));
  }
  if (auto *run = run_modes.instance()) {
    uint8_t selected = run->GetCurrentMode();
    uint8_t mode = robot_link_run_mode(&shared.view, selected);
    if (mode != selected)
      (void)run->UpdateCurrentMode(mode);
  }
  bool mop = (miot.have & RVC_HAVE_MOP) && miot.mop;
  if (auto *clean = clean_modes.instance()) {
    if (mop != shared.mop) {
      shared.mop = mop;
      clean->ReportSupportedModesChange();
    }
    if (shared.view.clean_known && clean->GetCurrentMode() != shared.view.clean_mode)
      (void)clean->UpdateCurrentMode(shared.view.clean_mode);
  }
  if (miot.have & RVC_HAVE_BATTERY) {
    update_u8(PowerSource::Id, PowerSource::Attributes::BatPercentRemaining::Id,
              esp_matter_nullable_uint8(rvc_battery_half_percent(miot.battery)));
    update_u8(PowerSource::Id, PowerSource::Attributes::BatChargeLevel::Id,
              esp_matter_enum8(rvc_battery_charge_level(miot.battery)));
  }
  update_u8(PowerSource::Id, PowerSource::Attributes::BatChargeState::Id,
            esp_matter_enum8(rvc_battery_charge_state(&miot)));
}

bool create_power_source(endpoint_t *ep) {
  cluster::power_source::config_t config;
  config.status = 1; /* Active */
  strcpy(config.description, "Battery");
  config.feature_flags = cluster::power_source::feature::battery::get_id() |
                         cluster::power_source::feature::rechargeable::get_id();
  config.features.battery.bat_replaceability = 3; /* FactoryReplaceable */
  auto *cluster = cluster::power_source::create(ep, &config, CLUSTER_FLAG_SERVER);
  return cluster && cluster::power_source::attribute::create_bat_percent_remaining(
                        cluster, nullable<uint8_t>(), nullable<uint8_t>(0), nullable<uint8_t>(200));
}

// This callback runs on the CHIP event loop even on an idle, unpaired
// appliance. The robot task cannot feed the CHIP watchdog on its behalf.
void chip_progress(chip::System::Layer *layer, void *) {
  rvc_watchdog_chip_progress();
  VerifyOrDie(layer->StartTimer(chip::System::Clock::Milliseconds32(1000), chip_progress,
                               nullptr) == CHIP_NO_ERROR);
}

bool start_server() {
  node::config_t root;
  node_t *node = node::create(&root, attribute_cb, identify_cb);
  if (!node)
    return false;
  // The common factory provider supplies this attribute on endpoint zero.
  if (!cluster::basic_information::attribute::create_serial_number(
          cluster::get(endpoint::get(node, 0), chip::app::Clusters::BasicInformation::Id), nullptr,
          0))
    return false;

#if !RVC_BENCH_J1
  if (!wifi_broker_configure())
    return false;
#endif

  endpoint::robotic_vacuum_cleaner::config_t config;
  config.identify.identify_type = 3; /* AudibleBeep: 6.1 makes the robot say where it is */
  config.rvc_run_mode.delegate = &run_modes;
  auto *ep = endpoint::robotic_vacuum_cleaner::create(node, &config, ENDPOINT_FLAG_NONE, nullptr);
  if (!ep || endpoint::get_id(ep) != kRvc)
    return false;
#if !RVC_BENCH_J1
  if (!matter_lan_token_init(ep))
    return false;
#endif

  /* The legacy data model creates RVC Operational State without its delegate: the cluster
   * (connectedhomeip's RvcOperationalStateCluster, with Pause, Resume, GoHome and its events)
   * is registered when the delegate's Instance is made, at start-up. */
  auto *op = cluster::get(ep, RvcOperationalState::Id);
  if (!op || cluster::set_delegate_and_init_callback(
                 op, cluster::delegate_cb::RvcOperationalStateDelegateInitCB, &op_states) != ESP_OK)
    return false;
  (void)cluster::operational_state::event::create_operational_error(op);

  cluster::rvc_clean_mode::config_t clean;
  clean.delegate = &clean_modes;
  if (!cluster::rvc_clean_mode::create(ep, &clean, CLUSTER_FLAG_SERVER))
    return false;
  if (!create_power_source(ep))
    return false;

#if !RVC_BENCH_J1
  // Count existing fabrics before the broker admits a new transaction.
  auto store = matter_storage_prepare_start();
  if (store != MATTER_STORAGE_HEALTHY)
    RVC_LOG(E, "Storage below reserve (%d)", static_cast<int>(store));
#endif
#if CONFIG_ENABLE_OTA_REQUESTOR && !RVC_BENCH_J1
  if (!rvc_ota_configure())
    return false;
#endif
#if CONFIG_BT_NIMBLE_ENABLED
  // Leave the Matter service data intact. Active scanners can obtain the
  // complete local name from the separate 31-byte scan response.
  static_assert(std::string_view(MIOT_PRODUCT_NAME) == CHIP_DEVICE_CONFIG_DEVICE_NAME);
  constexpr size_t length = sizeof(MIOT_PRODUCT_NAME) - 1;
  static_assert(length + 2 <= 31);
  uint8_t response[length + 2] = {length + 1, 0x09};
  memcpy(response + 2, MIOT_PRODUCT_NAME, length);
  if (chip::DeviceLayer::Internal::BLEMgrImpl().ConfigureScanResponseData(
          chip::ByteSpan(response)) != CHIP_NO_ERROR)
    RVC_LOG(W, "BLE scan response name unavailable");
#endif
  if (esp_matter::start(event_cb) != ESP_OK)
    return false;
  {
    lock::ScopedChipStackLock lock(portMAX_DELAY);
#if !RVC_BENCH_J1
    auto &server = chip::Server::GetInstance();
    if (server.GetFailSafeContext().IsFailSafeFullyDisarmed())
      wifi_broker_rvc_fabrics_changed(true, server.GetFabricTable().FabricCount());
#endif
    if (chip::DeviceLayer::SystemLayer().StartTimer(chip::System::Clock::Milliseconds32(1000),
                                                    chip_progress, nullptr) != CHIP_NO_ERROR)
      return false;
    rvc_watchdog_start();
  }
#if !RVC_BENCH_J1
  ble_policy_release();
#endif
  shared.started = true;
  rvc_task_init(&shared.task);
  return true;
}

} // namespace

#if RVC_BENCH_J1
// The shared SDK calls this after CASE access checks and before committing
// the fabric. The normal Matter BLE driver and saved stations need no J1 lease.
extern "C" CHIP_ERROR threeh_wifi_prepare_complete(uint8_t index, uint8_t operation) {
  if (!setup.Active())
    return CHIP_NO_ERROR;
  LocalNetwork actual;
  if (!local.station_addressed() || !actual.read() || !setup.Bind(index, operation, actual.state))
    return CHIP_ERROR_INCORRECT_STATE;
  return CHIP_NO_ERROR;
}

/* The pinned SDK invokes this hook after validating CASE and committing
 * fabric data, before returning success to the commissioner. */
extern "C" CHIP_ERROR threeh_wifi_finalize() {
  auto &kvs = chip::DeviceLayer::PersistedStorage::KeyValueStoreMgr();
  wifi_config_t cfg{};
  StationProfile profile;
  esp_err_t err = esp_wifi_get_config(WIFI_IF_STA, &cfg);
  LocalNetwork actual;
  if (err == ESP_OK && setup.Active()) {
    actual.take(cfg.sta);
    if (!setup.CanFinish(actual.state))
      err = ESP_FAIL;
  }
  if (err == ESP_OK) {
    memcpy(profile.ssid, cfg.sta.ssid, sizeof(profile.ssid));
    memcpy(profile.pass, cfg.sta.password, sizeof(profile.pass));
  }
  chip::Crypto::ClearSecretData(reinterpret_cast<uint8_t *>(&cfg), sizeof(cfg));
  if (err != ESP_OK)
    return CHIP_ERROR_INTERNAL;

  if (!profile.ssid[0]) {
    CHIP_ERROR result = kvs.Delete(kStationKey);
    return result == CHIP_ERROR_PERSISTED_STORAGE_VALUE_NOT_FOUND ? CHIP_NO_ERROR : result;
  }

  CHIP_ERROR result = kvs.Put(kStationKey, &profile, sizeof(profile));
  if (result == CHIP_NO_ERROR && setup.Active() && !setup.Finish(actual.state))
    return CHIP_ERROR_INTERNAL;
  RVC_LOG(I, "RVC-B9 station_saved=%d", result == CHIP_NO_ERROR);
  return result;
}

extern "C" bool matter_rvc_start(void) {
  chip::Logging::SetLogRedirectCallback([](const char *, uint8_t, const char *, va_list) {});
  if (!restore_station()) {
    RVC_LOG(E, "RVC-B9 station_restore_failed");
    return false;
  }
  return start_server();
}
#else
extern "C" bool matter_rvc_start(void) {
  chip::Logging::SetLogRedirectCallback([](const char *, uint8_t, const char *, va_list) {});
  return start_server();
}
#endif

extern "C" void matter_rvc_tick(void) {
  static unsigned pass;
  static uint32_t next_poll_s;
  if (!shared.started)
    return;
#if !RVC_BENCH_J1
  // Only the CHIP task may shut down the BLE manager and release the controller.
  (void)chip::DeviceLayer::PlatformMgr().ScheduleWork(
      [](intptr_t) {
        auto &server = chip::Server::GetInstance();
        bool open = server.GetCommissioningWindowManager().IsCommissioningWindowOpen();
        bool fabric = server.GetFabricTable().FabricCount() != 0;
        commissioned.store(fabric);
        window_open.store(open);
        ble_policy_window(open, fabric);
      },
      0);
#endif
  uint32_t now = now_s();
  rvc_miot_t miot;
  robot_link_snapshot(&miot);
  {
    lock::ScopedChipStackLock lock(portMAX_DELAY);
#if RVC_BENCH_J1
    local.poll();
#endif
    robot_link_advance(&miot);
    apply(miot);
#if !RVC_BENCH_J1
    // A silent MCU may take longer to expire a GET than our active polling
    // interval. Let the queue drain so lifecycle can reserve the restart.
    if (wifi_broker_rvc_restart_pending())
      return;
#endif
  }
  if (now >= next_poll_s) {
    if (robot_link_poll(pass))
      ++pass;
    unsigned interval = now < poll_soon_until_s ? 2 : rvc_poll_interval_s(&shared.view);
    next_poll_s = now + interval;
  }
}

#if !RVC_BENCH_J1
extern "C" bool matter_rvc_commissioned(void) { return commissioned.load(); }
extern "C" bool matter_rvc_window_open(void) { return window_open.load(); }
#endif

extern "C" void matter_rvc_factory_reset(void) {
  RVC_LOG(W, "Factory reset from the MCU");
#if RVC_BENCH_J1
  esp_matter::factory_reset();
#else
  chip::DeviceLayer::ConfigurationMgr().InitiateFactoryReset();
#endif
}
