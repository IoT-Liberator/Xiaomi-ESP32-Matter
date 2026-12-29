#include "matter_autocurve.h"
#include "operating_commands.h"
#include "operating_values.h"
#include "purifier_endpoints.h"
extern "C" {
#include "autocurve_link.h"
#include "autocurve_matter.h"
#include "autocurve_safe.h"
#include "autocurve_store.h"
#include "mcu_link.h"
#include "mcu_port.h"
#include "purifier_model.h"
}
#include <app-common/zap-generated/cluster-objects.h>
#include <app/AttributeValueEncoder.h>
#include <app/server-cluster/DefaultServerCluster.h>
#include <app/server-cluster/ServerClusterInterfaceRegistry.h>
#include <cstring>
#include <esp_app_desc.h>
#include <esp_attr.h>
#include <esp_log.h>
#include <esp_matter_data_model_provider.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <iterator>
#include <system/SystemClock.h>

using namespace esp_matter;
using namespace chip::app;
using namespace chip::app::Clusters;
using chip::Protocols::InteractionModel::Status;

namespace matter_autocurve {
namespace {
const char *TAG = "autocurve";
// A start of the group that has not come back by then never will (docs/AUTO_CURVE.md).
constexpr uint64_t kSupervisorUs = 60ull * 1000 * 1000;

autocurve_store_t store;
autocurve_state_t state;
bool ready;     // the group exists on this boot and the state is the stored one
bool resetting; // a factory reset erased the state: nothing more is stored on this boot
bool in_safe;   // safe mode on this boot: the group is left out
// Survives every reset but a loss of power. Not initialised by the start-up code.
RTC_NOINIT_ATTR autocurve_safe_rtc_t safe_rtc;
esp_timer_handle_t supervisor;

// A start of the group failed: safe mode from the next start on, which follows at once.
[[noreturn]] void fail(const char *why) {
  ESP_LOGE(TAG, "%s: restart without Operating Profiles until power-off", why);
  autocurve_safe_fail(&safe_rtc);
  esp_restart();
}

// Whether this boot is in safe mode; when not, the start of the group begins under the
// supervisor.
bool enter() {
  esp_reset_reason_t reason = esp_reset_reason();
  bool power_lost = reason == ESP_RST_POWERON || reason == ESP_RST_BROWNOUT ||
                    reason == ESP_RST_EXT || reason == ESP_RST_UNKNOWN;
  if (autocurve_safe_boot(&safe_rtc, esp_app_get_description()->app_elf_sha256, power_lost))
    return false;
  esp_timer_create_args_t args = {};
  args.callback = [](void *) {
    if (autocurve_safe_starting(&safe_rtc))
      fail("Operating Profiles start over 60 s");
  };
  args.name = "autocurve_sup";
  if (esp_timer_create(&args, &supervisor) != ESP_OK ||
      esp_timer_start_once(supervisor, kSupervisorUs) != ESP_OK) {
    ESP_LOGE(TAG, "No start supervisor: Operating Profiles off");
    return false;
  }
  autocurve_safe_begin(&safe_rtc);
  return true;
}

// The state is shared with the port task, which loads the sets and stores their revisions: every
// read-change-commit of it holds the port lock.
struct Locked {
  Locked() { mcu_port_lock(); }
  ~Locked() { mcu_port_unlock(); }
  Locked(const Locked &) = delete;
  Locked &operator=(const Locked &) = delete;
};

uint32_t now_ms() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }

// The port task's commit of revisions it allocated in the state, under the port lock.
bool commit_current() {
  return !resetting && autocurve_store_commit(&store, &state) == AUTOCURVE_STORE_OK;
}

uint64_t mark_now() {
  chip::System::Clock::Microseconds64 now{};
  bool known = chip::System::SystemClock().GetClock_RealTime(now) == CHIP_NO_ERROR;
  return autocurve_mark(known, now.count() / 1000000u);
}

Status commit(const autocurve_state_t &next) {
  if (resetting)
    return Status::Failure;
  switch (autocurve_store_commit(&store, &next)) {
  case AUTOCURVE_STORE_OK:
    state = next;
    return Status::Success;
  case AUTOCURVE_STORE_NO_SPACE:
    return Status::ResourceExhausted;
  default:
    return Status::Failure;
  }
}

namespace op = operating_profiles;
using chip::ReadOnlyBufferBuilder;
using chip::Access::Privilege;
class Profiles final : public DefaultServerCluster {
  autocurve_attrs_t reported = AUTOCURVE_NO_FEEDBACK;

public:
  Profiles() : DefaultServerCluster(ConcreteClusterPath(PURIFIER_EP_CONTROL, op::ClusterId)) {}
  CHIP_ERROR Attributes(const ConcreteClusterPath &,
                        ReadOnlyBufferBuilder<DataModel::AttributeEntry> &builder) override {
    ReturnErrorOnFailure(
        builder.EnsureAppendCapacity(std::size(op::Attributes) + GlobalAttributes().size()));
    for (uint8_t id : op::Attributes) {
      chip::BitFlags<DataModel::AttributeQualityFlags> flags;
      flags.Set(DataModel::AttributeQualityFlags::kListAttribute, op::is_list(id));
      ReturnErrorOnFailure(
          builder.Append(DataModel::AttributeEntry(id, flags, Privilege::kView, std::nullopt)));
    }
    return builder.AppendElements(GlobalAttributes());
  }
  CHIP_ERROR
  AcceptedCommands(const ConcreteClusterPath &,
                   ReadOnlyBufferBuilder<DataModel::AcceptedCommandEntry> &builder) override {
    using namespace op::commands;
    static constexpr DataModel::AcceptedCommandEntry entries[] = {
        {SetProfile, {}, Privilege::kManage},
        {SetContext, {}, Privilege::kManage},
        {SetParticleResponse, {}, Privilege::kManage},
        {SetContextRule, {}, Privilege::kManage},
        {SetStartUpContext, {}, Privilege::kManage}};
    return builder.ReferenceExisting(entries);
  }
  DataModel::ActionReturnStatus ReadAttribute(const DataModel::ReadAttributeRequest &request,
                                              AttributeValueEncoder &encoder) override {
    const auto id = request.path.mAttributeId;
    if (id == Clusters::Globals::Attributes::FeatureMap::Id)
      return encoder.Encode(op::FeatureMap);
    if (id == Clusters::Globals::Attributes::ClusterRevision::Id)
      return encoder.Encode(op::Revision);
    autocurve_state_t snapshot;
    const auto &status = reported; // Same snapshot as the cluster data version.
    {
      Locked locked;
      snapshot = state;
    }
    switch (id) {
    case op::SupportedProfiles:
    case op::ProfileAssignments:
    case op::ContextRules:
      return encoder.EncodeList([&](const auto &list) -> CHIP_ERROR {
        unsigned count = id == op::SupportedProfiles ? std::size(op::Catalog)
                         : id == op::ContextRules    ? AUTOCURVE_SLOTS
                                                     : 3;
        for (uint8_t i = 0; i < count; ++i) {
          if (id == op::ContextRules && !snapshot.ctx[i])
            continue;
          ReturnErrorOnFailure(list.Encode(op::Value{uint8_t(id), i, snapshot, status.applied}));
        }
        return CHIP_NO_ERROR;
      });
    case op::ApplicationState:
      return encoder.Encode(status.application);
    case op::Pending:
      return encoder.Encode(status.pending);
    case op::ApplicationError:
      return encoder.Encode(status.error);
    case op::ActiveProfile:
      if (status.applied.scenario == AUTOCURVE_NO_SCENARIO)
        return encoder.EncodeNull();
      [[fallthrough]];
    case op::Context:
    case op::SelectedProfile:
    case op::ParticleResponse:
    case op::StartUpContext:
      return encoder.Encode(op::Value{uint8_t(id), 0, snapshot, status.applied});
    default:
      return Status::UnsupportedAttribute;
    }
  }

  // The Interaction Model checks the command's Manage privilege from AcceptedCommands.
  std::optional<DataModel::ActionReturnStatus>
  InvokeCommand(const DataModel::InvokeRequest &request, chip::TLV::TLVReader &reader,
                CommandHandler *) override {
    if (request.subjectDescriptor.authMode != chip::Access::AuthMode::kCase ||
        request.GetAccessingFabricIndex() == chip::kUndefinedFabricIndex)
      return Status::UnsupportedAccess;
    if (!ready)
      return Status::InvalidInState;
    const auto command = request.path.mCommandId;
    autocurve_state_t before, next;
    {
      Locked locked;
      before = next = state;
      bool modified;
      const auto mark = command == op::commands::SetContext ? mark_now() : AUTOCURVE_T_UNKNOWN;
      auto result = op::apply(command, reader, next, mark, modified);
      if (result != Status::Success || !modified)
        return result;
      result = commit(next);
      if (result != Status::Success)
        return result;
      if (command == op::commands::SetContext)
        autocurve_link_switch_changed(before.f_away, before.f_night, now_ms());
      else if (command == op::commands::SetProfile || command == op::commands::SetParticleResponse)
        autocurve_link_edit();
    }
    changed(before, next);
    refresh();
    return Status::Success;
  }
  void changed(const autocurve_state_t &before, const autocurve_state_t &after) {
    if (before.home != after.home || before.away != after.away || before.night != after.night)
      NotifyAttributeChanged(op::ProfileAssignments);
    if (before.f_away != after.f_away || before.f_night != after.f_night)
      NotifyAttributeChanged(op::Context);
    if (!op::same(op::selected(before), op::selected(after)))
      NotifyAttributeChanged(op::SelectedProfile);
    if (before.gamma_index != after.gamma_index || before.offset_index != after.offset_index)
      NotifyAttributeChanged(op::ParticleResponse);
    if (before.sou_away != after.sou_away || before.sou_night != after.sou_night)
      NotifyAttributeChanged(op::StartUpContext);
    if (memcmp(before.ctx, after.ctx, sizeof(before.ctx)))
      NotifyAttributeChanged(op::ContextRules);
  }
  void refresh() {
    autocurve_attrs_t current;
    {
      Locked locked;
      current = autocurve_link_attrs(now_ms(), store.degraded);
    }
    if (!op::same(reported.applied, current.applied))
      NotifyAttributeChanged(op::ActiveProfile);
    if (reported.application != current.application)
      NotifyAttributeChanged(op::ApplicationState);
    if (reported.pending != current.pending)
      NotifyAttributeChanged(op::Pending);
    if (reported.error != current.error)
      NotifyAttributeChanged(op::ApplicationError);
    reported = current;
  }
};
LazyRegisteredServerCluster<Profiles> profiles;

void init(uint16_t) {
  if (!profiles.IsConstructed())
    profiles.Create();
  if (data_model::provider::get_instance().registry().Register(profiles.Registration()) !=
      CHIP_NO_ERROR)
    fail("Operating Profiles registration");
}
void shutdown(uint16_t, ClusterShutdownType type) {
  if (!profiles.IsConstructed())
    return;
  (void)data_model::provider::get_instance().registry().Unregister(&profiles.Cluster(), type);
  if (type == ClusterShutdownType::kPermanentRemove)
    profiles.Destroy();
}
} // namespace

bool create(node_t *node) {
  if (!enter()) {
    in_safe = true;
    ESP_LOGW(TAG, "Safe mode: Operating Profiles omitted until the power goes");
    return true;
  }
  if (!autocurve_store_load(&store, &state)) {
    // Nothing was created: safe mode on this boot already, and on the next ones.
    autocurve_safe_fail(&safe_rtc);
    (void)esp_timer_stop(supervisor);
    in_safe = true;
    ESP_LOGE(TAG, "Profile state unreadable: Operating Profiles off");
    return true;
  }
  char skip[AUTOCURVE_SKIP_MAX];
  (void)autocurve_store_skip_take(skip);
  autocurve_state_t booted = state;
  if (autocurve_boot_policies(&booted, skip, esp_app_get_description()->version) &&
      commit(booted) != Status::Success)
    ESP_LOGE(TAG, "Startup policies not applied: not stored");
  auto *ep = endpoint::get(node, PURIFIER_EP_CONTROL);
  auto *server = ep ? cluster::create(ep, op::ClusterId, CLUSTER_FLAG_SERVER) : nullptr;
  if (!server || cluster::set_init_and_shutdown_callbacks(server, init, shutdown) != ESP_OK)
    fail("Operating Profiles creation");
  {
    Locked locked;
    autocurve_link_init(&state, commit_current);
  }
  ready = true;
  return true;
}

void started() {
  if (!ready)
    return;
  if (!composition_ok())
    fail("Operating Profiles not as created");
  (void)esp_timer_stop(supervisor);
  autocurve_safe_done(&safe_rtc);
  Locked locked;
  autocurve_link_group_started();
}

bool safe() { return in_safe; }

namespace {
purifier_schedule_clock_t rule_clock;
bool recovered;

// The context rules due at this local minute: both switches in one commit and one evaluation.
void run_rules(uint64_t local_minute) {
  uint8_t action[2];
  uint8_t weekday = (local_minute / 1440 + 5) % 7; // the CHIP epoch is a Saturday; Monday 0
  autocurve_state_t before, next;
  {
    Locked locked;
    autocurve_rules_at(state.ctx, weekday, local_minute % 1440, action);
    if (!action[AUTOCURVE_AWAY] && !action[AUTOCURVE_NIGHT])
      return;
    before = next = state;
    uint64_t mark = mark_now();
    if (action[AUTOCURVE_AWAY] && next.f_away != (action[AUTOCURVE_AWAY] == 1)) {
      next.f_away = !next.f_away;
      next.t_away = mark;
    }
    if (action[AUTOCURVE_NIGHT] && next.f_night != (action[AUTOCURVE_NIGHT] == 1)) {
      next.f_night = !next.f_night;
      next.t_night = mark;
    }
    if (next.f_away == before.f_away && next.f_night == before.f_night)
      return;
    autocurve_revise(&next, false);
    if (commit(next) != Status::Success) {
      ESP_LOGE(TAG, "Context rule not stored");
      return;
    }
    autocurve_link_switch_changed(before.f_away, before.f_night, now_ms());
  }
  profiles.Cluster().changed(before, next);
}

// Local minutes to UTC with today's offset: a historical change of the offset is not known
// (docs/AUTO_CURVE.md, "Context rules").
bool local_to_utc(void *ctx, int64_t local_min, int64_t *utc_s) {
  *utc_s = (local_min - *static_cast<const int64_t *>(ctx)) * 60;
  return true;
}

// Once per boot, when UTC and the local offset are known: the last occurrence of the last 7 days
// of each switch, if newer than its mark. Never a switch of the mode.
void recover(uint64_t local_minute, uint64_t chip_utc_s) {
  recovered = true;
  int64_t utc = static_cast<int64_t>(chip_utc_s + AUTOCURVE_CHIP_EPOCH_S);
  int64_t offset_min = static_cast<int64_t>(local_minute) - static_cast<int64_t>(chip_utc_s / 60);
  autocurve_state_t before, next;
  {
    Locked locked;
    before = next = state;
    unsigned marked = 0;
    unsigned changed = autocurve_recover(&next, utc, local_to_utc, &offset_min, &marked);
    if (!changed && !marked)
      return;
    if (commit(next) != Status::Success) {
      ESP_LOGE(TAG, "Context rule recovery not stored");
      return;
    }
    if (changed)
      autocurve_link_edit(); // new revisions; an unsent switch gives way
  }
  profiles.Cluster().changed(before, next);
}
} // namespace

void tick(bool local_valid, uint64_t local_minute) {
  if (!ready)
    return;
  chip::System::Clock::Microseconds64 utc;
  bool utc_valid = local_valid &&
                   chip::System::SystemClock().GetClock_RealTime(utc) == CHIP_NO_ERROR &&
                   utc.count() / 1000000u >= AUTOCURVE_CHIP_EPOCH_S;
  if (!recovered && utc_valid)
    recover(local_minute, utc.count() / 1000000u - AUTOCURVE_CHIP_EPOCH_S);
  if (purifier_schedule_due(&rule_clock, local_valid, local_minute)) {
    run_rules(local_minute);
    rule_clock.pending = false;
  }
  profiles.Cluster().refresh();
}

FanAuto fan_auto() {
  if (!ready)
    return FanAuto::Today;
  Locked locked;
  switch (autocurve_link_fan_auto(mcu_port_mutation_pending())) {
  case AUTOCURVE_FAN_TODAY:
    return FanAuto::Today;
  case AUTOCURVE_FAN_BUSY:
    return FanAuto::Busy;
  case AUTOCURVE_FAN_SET_AUTO: /* sent even while a switch to Sleep is in flight */
    return mcu_link_set_power_mode(true, AUTOCURVE_MODE_AUTO) ? FanAuto::Done : FanAuto::Busy;
  default: /* Sleep stays, or the start waits for its set */
    return FanAuto::Done;
  }
}

bool program(bool on, uint8_t mode, uint64_t expires) {
  // Nothing of a rule is sent after its minute.
  if (mcu_port_now_ms() >= expires)
    return false;
  if (ready) {
    Locked locked;
    int sent = autocurve_link_program(on, mode);
    if (sent >= 0)
      return sent > 0;
  }
  return mcu_port_program(on, mode, expires);
}

bool factory_reset() {
  Locked locked;
  if (resetting)
    return true;
  resetting = true;
  if (autocurve_store_reset(&store) != AUTOCURVE_STORE_OK) {
    resetting = false;
    ESP_LOGE(TAG, "Reset refused: profiles not erased");
    return false;
  }
  char skip[AUTOCURVE_SKIP_MAX];
  (void)autocurve_store_skip_take(skip);
  return true;
}

bool pm_average(float *out) {
  if (!ready)
    return false;
  Locked locked;
  uint16_t x10;
  if (!autocurve_link_pm_average(now_ms(), &x10))
    return false;
  *out = x10 / 10.0f;
  return true;
}

bool start_busy() {
  if (!ready)
    return false;
  Locked locked;
  return autocurve_link_start_busy();
}

bool sleep_is_auto() {
  if (!ready)
    return false;
  Locked locked;
  return autocurve_link_sleep_is_auto();
}

bool rules_active() {
  if (!ready)
    return false;
  Locked locked;
  for (uint32_t rule : state.ctx)
    if (autocurve_rule_enabled(rule))
      return true;
  return false;
}

bool context_mode(uint8_t mode) {
  if (!ready)
    return false;
  Locked locked;
  return autocurve_link_context_mode(mode);
}

} // namespace matter_autocurve

extern "C" void autocurve_ota_target(const char *version) {
  if (matter_autocurve::ready && !matter_autocurve::resetting &&
      !autocurve_store_skip_write(&matter_autocurve::store, version))
    ESP_LOGW(matter_autocurve::TAG, "The start-up policies will apply after this update");
}
