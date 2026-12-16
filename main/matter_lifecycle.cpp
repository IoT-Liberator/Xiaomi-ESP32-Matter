#include "matter_lifecycle.h"
#include "admin_arm.h"
#include "ble_policy.h"
#include "boot_health.h"
#include "matter_factory.h"
#include "matter_features.h"
#include "matter_storage_guard.h"
#include "matter_store_gate.h"
#include "purifier_wire.h"
#include "sdkconfig.h"
#include "vendor_contract.h"
#include "xiaomi_enrollment.h"
#if CONFIG_MCU_MIIO_EXT && !PURIFIER_COMPANION
#include "matter_autocurve.h"
#endif
extern "C" {
#include "mcu_link.h"
}
#include "diag_journal.h"
#include <access/AccessControl.h>
#include <app/CommandHandler.h>
#include <app/server/CommissioningWindowManager.h>
#include <app/server/Server.h>
#include <atomic>
#include <credentials/CHIPCert.h>
#include <crypto/CHIPCryptoPAL.h>
#include <cstring>
#include <esp_log.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <lib/support/DefaultStorageKeyAllocator.h>
#include <platform/CHIPDeviceLayer.h>
#include <platform/ConfigurationManager.h>
#include <platform/KeyValueStoreManager.h>
using namespace chip;
using namespace chip::app;
namespace {
constexpr uint32_t Vendor = vendor_contract::Cluster;
using Lifecycle = vendor_contract::Lifecycle;
std::atomic<Lifecycle> last_result{Lifecycle::None};
std::atomic<bool> commissioned{false};
admin_arm_t reset_arm, token_arm;
// A CASE session with Administer on the command's path, and an empty TLV structure.
bool administrator(CommandHandler *handler, const ConcreteCommandPath &path, TLV::TLVReader &reader,
                   Access::SubjectDescriptor &subject) {
  if (!handler || path.mEndpointId != 1 || path.mClusterId != Vendor)
    return false;
  subject = handler->GetSubjectDescriptor();
  Access::RequestPath access;
  access.cluster = Vendor;
  access.endpoint = 1;
  access.requestType = Access::RequestType::kCommandInvokeRequest;
  access.entityId = path.mCommandId;
  if (subject.authMode != Access::AuthMode::kCase || subject.fabricIndex == kUndefinedFabricIndex ||
      Access::GetAccessControl().Check(subject, access, Access::Privilege::kAdminister) !=
          CHIP_NO_ERROR)
    return false;
  TLV::TLVType outer;
  return reader.GetType() == TLV::kTLVType_Structure &&
         reader.EnterContainer(outer) == CHIP_NO_ERROR && reader.Next() == CHIP_END_OF_TLV &&
         reader.ExitContainer(outer) == CHIP_NO_ERROR;
}
// LanTokenResponse: field 0, the token. The bytes live on the caller's stack and are wiped there.
struct TokenResponse final : DataModel::EncodableToTLV {
  const uint8_t *token;
  explicit TokenResponse(const uint8_t *t) : token(t) {}
  CHIP_ERROR EncodeTo(TLV::TLVWriter &writer, TLV::Tag tag) const override {
    TLV::TLVType outer;
    ReturnErrorOnFailure(writer.StartContainer(tag, TLV::kTLVType_Structure, outer));
    ReturnErrorOnFailure(writer.Put(TLV::ContextTag(0), ByteSpan(token, 16)));
    return writer.EndContainer(outer);
  }
};
// Registered without COMMAND_FLAG_CUSTOM, so that it answers with data: it adds the response or
// the status itself. The token is never logged.
esp_err_t read_token(const ConcreteCommandPath &path, TLV::TLVReader &reader, void *opaque) {
  auto *handler = static_cast<CommandHandler *>(opaque);
  if (!handler)
    return ESP_ERR_INVALID_ARG;
  Access::SubjectDescriptor subject{};
  bool admin = administrator(handler, path, reader, subject);
  if (!admin_arm_take(&token_arm, admin, subject.fabricIndex, subject.subject,
                      esp_timer_get_time() / 1000, handler->IsTimedInvoke())) {
    handler->AddStatus(path, Protocols::InteractionModel::Status::UnsupportedAccess);
    return ESP_ERR_INVALID_STATE;
  }
  XiaomiEnrollment::Snapshot snapshot;
  if (!xiaomi_enrollment().Read(snapshot) || !snapshot.data.lan_token_present) {
    wifi_broker::Wipe(&snapshot, sizeof(snapshot));
    handler->AddStatus(path, Protocols::InteractionModel::Status::NotFound);
    return ESP_ERR_NOT_FOUND;
  }
  uint8_t token[16];
  memcpy(token, snapshot.data.lan_token.data(), sizeof(token));
  wifi_broker::Wipe(&snapshot, sizeof(snapshot));
  handler->AddResponse(path, vendor_contract::Command::LanTokenResponse, TokenResponse(token));
  wifi_broker::Wipe(token, sizeof(token));
  return ESP_OK;
}
static esp_err_t command(const ConcreteCommandPath &path, TLV::TLVReader &reader, void *opaque) {
  auto *handler = static_cast<CommandHandler *>(opaque);
  Access::SubjectDescriptor subject{};
  if (!administrator(handler, path, reader, subject))
    return ESP_ERR_INVALID_STATE;
  uint64_t now = esp_timer_get_time() / 1000;
  bool accepted = false;
  switch (path.mCommandId) {
  case vendor_contract::Command::Commission:
    accepted = mcu_link_schedule_lifecycle(MIOT_LIFE_COMMISSION);
    break;
  case vendor_contract::Command::Restart:
    accepted = mcu_link_schedule_lifecycle(MIOT_LIFE_REBOOT);
    break;
  case vendor_contract::Command::ArmReset:
    return admin_arm_set(&reset_arm, true, subject.fabricIndex, subject.subject, now)
               ? ESP_OK
               : ESP_ERR_INVALID_STATE;
  case vendor_contract::Command::ArmLanToken:
    return admin_arm_set(&token_arm, true, subject.fabricIndex, subject.subject, now)
               ? ESP_OK
               : ESP_ERR_INVALID_STATE;
  case vendor_contract::Command::FactoryReset:
    if (!admin_arm_take(&reset_arm, true, subject.fabricIndex, subject.subject, now,
                        handler->IsTimedInvoke()))
      return ESP_ERR_INVALID_STATE;
    accepted = mcu_link_schedule_lifecycle(MIOT_LIFE_FACTORY_RESET);
    break;
  case vendor_contract::Command::ConfirmPeerReset:
    // Explicit administrator assertion: MCU has actually been reset independently.
    // An ESP restart or elapsed time is not sufficient evidence.
    accepted = mcu_link_confirm_peer_reset();
    if (accepted)
      matter_features_manual();
    break;
  default:
    return ESP_ERR_INVALID_ARG;
  }
  if (accepted)
    last_result.store(path.mCommandId == vendor_contract::Command::ConfirmPeerReset
                          ? Lifecycle::Completed
                          : Lifecycle::Pending);
  return accepted ? ESP_OK : ESP_ERR_INVALID_STATE;
}
// The Auto curve's state goes first: when it cannot be erased nothing else is (docs/AUTO_CURVE.md).
bool profiles_reset() {
#if CONFIG_MCU_MIIO_EXT && !PURIFIER_COMPANION
  return matter_autocurve::factory_reset();
#else
  return true;
#endif
}
void perform(intptr_t action) {
  bool ok = false;
  if (action == MIOT_LIFE_COMMISSION) {
    auto &window = Server::GetInstance().GetCommissioningWindowManager();
    if (window.IsCommissioningWindowOpen())
      window.CloseCommissioningWindow();
    // No window for a fabric the storage could not take (docs/STORAGE_MAP.md).
    matter_lifecycle_refresh_fabrics();
    ok = matter_storage_room_for_fabric() &&
         window.OpenBasicCommissioningWindow(System::Clock::Seconds16(300),
                                             CommissioningWindowAdvertisement::kAllSupported) ==
             CHIP_NO_ERROR;
  } else if (action == MIOT_LIFE_FACTORY_RESET) {
    // From the vendor command or the stock MCU's `restore`. Not while a new image is on trial:
    // the reset writes the Wi-Fi journal, and the other image may still have to read it.
    if (boot_health_may_return())
      ESP_LOGE("matter_3h", "Reset refused: image on trial");
    else if (profiles_reset() && matter_features_reset_preferences()) {
      DeviceLayer::ConfigurationMgr().InitiateFactoryReset();
      ok = true; // SDK executes reset asynchronously; docs/STORAGE_MAP.md lists what it erases.
    }
  }
  last_result.store(ok ? Lifecycle::Completed : Lifecycle::Failed);
  if (action != MIOT_LIFE_FACTORY_RESET || !ok)
    mcu_link_lifecycle_finished();
}
} // namespace
bool matter_lifecycle_init(esp_matter::endpoint_t *ep) {
  auto *vendor = esp_matter::cluster::get(ep, Vendor);
  // The MCU's request for a commissioning window is refused when no fabric fits.
  mcu_link_set_fabric_room(matter_storage_room_for_fabric);
  for (uint32_t id = vendor_contract::Command::Commission;
       id <= vendor_contract::Command::ArmLanToken; ++id)
    if (!esp_matter::command::create(
            vendor, id, esp_matter::COMMAND_FLAG_ACCEPTED | esp_matter::COMMAND_FLAG_CUSTOM,
            command))
      return false;
  return esp_matter::command::create(vendor, vendor_contract::Command::ReadLanToken,
                                     esp_matter::COMMAND_FLAG_ACCEPTED, read_token) &&
         esp_matter::command::create(vendor, vendor_contract::Command::LanTokenResponse,
                                     esp_matter::COMMAND_FLAG_GENERATED, nullptr);
}
extern "C" void matter_lifecycle_service(bool matter_started) {
  miot_lifecycle_action_t action = mcu_link_take_lifecycle();
  if (action == MIOT_LIFE_NONE)
    return;
  if (action == MIOT_LIFE_REBOOT) {
    // Admission blocked new UART RPCs and required idle transport; RTC/NVS retain uncertainty.
    // Said before it happens: the only restart that was silent (Dormitor bench, fl3 and fl4,
    // a SW_RESET 2.9 s after every power-on). Asked by the MCU, or by miIO.reboot or
    // boot.select_other through the same lifecycle queue.
    ESP_LOGW("matter_lifecycle", "Restart asked (MCU or miIO request); restarting");
    diag_event(DIAG_RESTART_SCHEDULED, 0);
    vTaskDelay(pdMS_TO_TICKS(20)); // the line out of the UART FIFO
    esp_restart();
    return;
  }
  last_result.store(Lifecycle::Pending);
  if (!matter_started ||
      DeviceLayer::PlatformMgr().ScheduleWork(perform, action) != CHIP_NO_ERROR) {
    last_result.store(Lifecycle::Failed);
    mcu_link_lifecycle_finished();
  }
}
// The reserve of main/matter_store_rule.h was computed for these limits of the SDK
// (tools/nvs_sizing.py has the derivation). A change of one of them that makes a must-succeed
// family larger stops the build here until the reserve has been computed again.
namespace {
constexpr unsigned BlobEntries(size_t bytes) {
  return 2 + static_cast<unsigned>((bytes + 31) / 32);
}
constexpr size_t kAclEntryBytes = // DefaultAclStorage.cpp, kEncodedEntryTotalBytes
    17 + 8 + 9 * CHIP_CONFIG_EXAMPLE_ACCESS_CONTROL_MAX_SUBJECTS_PER_ENTRY +
    14 * CHIP_CONFIG_EXAMPLE_ACCESS_CONTROL_MAX_TARGETS_PER_ENTRY;
constexpr size_t kMetadataBytes = 44, kKeyBytes = 109; // MetadataTLVMaxSize(), OpKeyTLVMaxSize()
constexpr size_t kSessionIndexBytes = // SimpleSessionResumptionStorage::MaxIndexSize()
    (1 + 19) * static_cast<size_t>(CHIP_CONFIG_CASE_SESSION_RESUME_CACHE_SIZE) + 6;
static_assert(static_cast<unsigned>(CHIP_CONFIG_MAX_FABRICS) == MATTER_STORE_MAX_FABRICS,
              "fabric limit");
static_assert(static_cast<unsigned>(CHIP_IM_MAX_NUM_SUBSCRIPTIONS) ==
                  MATTER_STORE_MAX_SUBSCRIPTIONS,
              "stored subscriptions");
static_assert(static_cast<unsigned>(CHIP_CONFIG_EXAMPLE_ACCESS_CONTROL_MAX_ENTRIES_PER_FABRIC) *
                      BlobEntries(kAclEntryBytes) <=
                  MATTER_STORE_ACL_ENTRIES,
              "access-control entries of a fabric");
static_assert(!CHIP_CONFIG_ENABLE_ACL_EXTENSIONS, "the access-control extension is not reserved");
static_assert(Credentials::kMaxCHIPCertLength <= MATTER_STORE_UNSPLIT_BLOB_BYTES,
              "a certificate must not be split over pages");
static_assert(3 * BlobEntries(Credentials::kMaxCHIPCertLength) + BlobEntries(kMetadataBytes) +
                      BlobEntries(kKeyBytes) <=
                  MATTER_STORE_COMMIT_ENTRIES,
              "records of a commit");
// The session index at its buffer bound, with a chunk header for every further page.
static_assert(BlobEntries(kSessionIndexBytes) + 14 <= MATTER_STORE_REWRITE_ENTRIES,
              "session index");
} // namespace
extern "C" bool matter_lifecycle_commissioned() { return commissioned.load(); }
void matter_lifecycle_refresh_fabrics() {
  uint8_t fabrics = Server::GetInstance().GetFabricTable().FabricCount();
  commissioned.store(fabrics != 0);
  matter_storage_set_fabrics(fabrics);
  // Neither may happen: a must-succeed write that found less than the floor, a handle the gate
  // had no slot for (its writes were not weighed).
  matter_store_gate_counters_t counters;
  matter_store_gate_counters(&counters);
  if (counters.below_floor || counters.untracked)
    ESP_LOGE("matter_3h", "Storage gate: %u below floor, %u untracked",
             static_cast<unsigned>(counters.below_floor),
             static_cast<unsigned>(counters.untracked));
}
// Called by the pinned SDK patch on the Matter task: by AddNOC and UpdateNOC before they change
// anything, and by the Administrator Commissioning cluster before it opens a window. AddNOC
// answers TableFull, UpdateNOC ResourceExhausted and the cluster Busy when this returns false.
extern "C" bool threeh_store_admit_fabric(bool update) {
  auto &server = Server::GetInstance();
  unsigned fabrics = server.GetFabricTable().FabricCount();
  matter_storage_set_fabrics(fabrics);
  bool admitted;
  if (update) {
    // What the access-control entries occupy now: that part of their reserve is already spent.
    unsigned acl_entries = 0;
    for (const FabricInfo &fabric : server.GetFabricTable())
      for (size_t entry = 0; entry < CHIP_CONFIG_EXAMPLE_ACCESS_CONTROL_MAX_ENTRIES_PER_FABRIC;
           ++entry) {
        size_t bytes = 0;
        auto key =
            DefaultStorageKeyAllocator::AccessControlAclEntry(fabric.GetFabricIndex(), entry);
        if (DeviceLayer::PersistedStorage::KeyValueStoreMgr().Get(key.KeyName(), nullptr, 0,
                                                                  &bytes) == CHIP_NO_ERROR)
          acl_entries += BlobEntries(bytes);
      }
    admitted = matter_storage_room_for_update(acl_entries);
  } else {
    admitted = matter_storage_room_for_fabric();
  }
  if (!admitted)
    ESP_LOGE("matter_3h", "No storage to %s a fabric", update ? "update" : "add");
  else if (!update && server.GetFailSafeContext().IsFailSafeArmed())
    matter_storage_set_fabrics(fabrics + 1); // AddNOC: the fabric that is now pending
  return admitted;
}
static std::atomic<bool> window_open;
extern "C" bool matter_lifecycle_window_open(void) { return window_open.load(); }
void matter_lifecycle_pairing_poll() {
  static int shown;       // what the panel was told: 0 nothing, 1 the code, 2 a timer alone
  static int window_kind; // 0 closed, 1 basic, 2 enhanced
  auto &manager = Server::GetInstance().GetCommissioningWindowManager();
  bool open = manager.IsCommissioningWindowOpen();
  window_open.store(open);
  ble_policy_window(open, commissioned.load());
  /* The factory code opens only a basic window, the one this unit opens itself. An enhanced
   * window (an admin's "turn on pairing mode", Apple Home's for one) has a passcode the admin
   * drew and shows on its own screen; the unit does not know it. Showing the factory code then
   * (fl4, Dormitor) sent the owner to a code that window cannot accept. */
  int kind = !open ? 0
             : manager.CommissioningWindowStatusForCluster() ==
                     chip::app::Clusters::AdministratorCommissioning::
                         CommissioningWindowStatusEnum::kEnhancedWindowOpen
                 ? 2
                 : 1;
  if (kind != window_kind) {
    ESP_LOGI("matter_3h", "Commissioning window %s",
             kind == 0   ? "closed"
             : kind == 1 ? "open (basic: the factory code)"
                         : "open (enhanced: the admin's code, not shown here)");
    diag_event(kind ? DIAG_WINDOW_OPEN : DIAG_WINDOW_CLOSED, (uint32_t)kind);
    window_kind = kind;
  }
  if (kind == shown)
    return;
  if (kind == 0) {
    mcu_link_pairing(nullptr, nullptr, 0);
    shown = 0;
    ESP_LOGI("matter_3h", "Panel: pairing indication hidden");
    diag_event(DIAG_PANEL_CODE_HIDDEN, 0);
    return;
  }
  if (kind == 2) {
    /* The owner's choice (2026-12-09): no pairing screen for an admin's window, only a timer and
     * a Matter mark over the normal screen (MIIO_EXTENSIONS.md §4, capability 32). The window's
     * own length is not given out by the stack: 900 s, the longest an admin may ask for and
     * Apple Home's; the panel's timer goes when the window closes, whichever comes first. */
    mcu_link_pairing(nullptr, nullptr, 900);
    shown = 2;
    ESP_LOGI("matter_3h", "Panel: an admin's window, timer only");
    diag_event(DIAG_PANEL_CODE_HIDDEN, 2);
    return;
  }
  matter_onboarding_t codes;
  if (!matter_factory_pairing_codes(&codes))
    return; // no factory record: nothing to show, tried again at the next poll
  // The window's own timeout closes it first; this bounds the code on a panel whose host stopped.
  mcu_link_pairing(codes.qr, codes.manual, 900);
  chip::Crypto::ClearSecretData(reinterpret_cast<uint8_t *>(&codes), sizeof(codes));
  shown = 1;
  ESP_LOGI("matter_3h", "Panel: pairing code shown");
  diag_event(DIAG_PANEL_CODE_SHOWN, 0);
}
uint8_t matter_lifecycle_result() { return static_cast<uint8_t>(last_result.load()); }
