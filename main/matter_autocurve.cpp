#include "matter_autocurve.h"
#include "matter_autocurve_composition.h"
#include "vendor_contract.h"
extern "C" {
#include "autocurve_link.h"
#include "autocurve_matter.h"
#include "autocurve_safe.h"
#include "autocurve_store.h"
#include "mcu_link.h"
#include "mcu_port.h"
#include "purifier_model.h"
}
#include <access/AccessControl.h>
#include <app/AttributeAccessInterface.h>
#include <app/AttributeAccessInterfaceRegistry.h>
#include <cstring>
#include <esp_app_desc.h>
#include <esp_attr.h>
#include <esp_log.h>
#include <esp_system.h>
#include <esp_timer.h>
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
  ESP_LOGE(TAG, "%s: restart without EP 6-12 until power-off", why);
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
      fail("EP 6-12 start over 60 s");
  };
  args.name = "autocurve_sup";
  if (esp_timer_create(&args, &supervisor) != ESP_OK ||
      esp_timer_start_once(supervisor, kSupervisorUs) != ESP_OK) {
    ESP_LOGE(TAG, "No start supervisor: EP 6-12 off");
    return false;
  }
  autocurve_safe_begin(&safe_rtc);
  return true;
}

// The mode tables of the five selectors, one after another: 4 + 3 + 4 + 10 + 13.
constexpr unsigned kOptions = 4 + 3 + 4 + AUTOCURVE_GAMMA_STEPS + AUTOCURVE_OFFSET_STEPS;
ModeOption options[kOptions];
ModeOption *first[AUTOCURVE_SEL_NONE];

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
  chip::System::Clock::Microseconds64 now;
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

// StartUpOnOff of EP8 and EP9: persisted by the application, ConstraintError outside null and
// 0 to 2. Reads and the other attributes fall through to the data model.
class StartUpAccess final : public AttributeAccessInterface {
public:
  StartUpAccess() : AttributeAccessInterface(chip::NullOptional, OnOff::Id) {}
  CHIP_ERROR Read(const ConcreteReadAttributePath &, AttributeValueEncoder &) override {
    return CHIP_NO_ERROR;
  }
  CHIP_ERROR Write(const ConcreteDataAttributePath &path, AttributeValueDecoder &decoder) override {
    autocurve_context_t which;
    if (!ready || path.mAttributeId != OnOff::Attributes::StartUpOnOff::Id ||
        !autocurve_switch_at(path.mEndpointId, &which))
      return CHIP_NO_ERROR;
    DataModel::Nullable<uint8_t> value;
    ReturnErrorOnFailure(decoder.Decode(value));
    uint8_t policy = value.IsNull() ? AUTOCURVE_POLICY_NULL : value.Value();
    if (!value.IsNull() && policy > 2)
      return CHIP_IM_GLOBAL_STATUS(ConstraintError);
    {
      Locked locked;
      if (policy != autocurve_policy_value(&state, which)) {
        autocurve_state_t next = state;
        (void)autocurve_policy_apply(&next, which, policy);
        Status status = commit(next);
        if (status != Status::Success)
          return CHIP_ERROR_IM_GLOBAL_STATUS_VALUE(status);
      }
    }
    auto val =
        esp_matter_nullable_enum8(value.IsNull() ? nullable<uint8_t>() : nullable<uint8_t>(policy));
    auto *attr = esp_matter::attribute::get(path.mEndpointId, OnOff::Id, path.mAttributeId);
    esp_err_t err = attr ? esp_matter::attribute::set_val(attr, &val, false) : ESP_FAIL;
    if (err != ESP_OK && err != ESP_ERR_NOT_FINISHED)
      return CHIP_IM_GLOBAL_STATUS(Failure);
    return CHIP_NO_ERROR;
  }
};
StartUpAccess startup_access;

constexpr uint16_t kPurifier = 1;
constexpr uint32_t kVendor = vendor_contract::Cluster;
constexpr uint32_t kRule0 = vendor_contract::Attribute::ContextRule0;

// ContextRule0 to 3 (vendor attributes 40 to 43 of EP1): Manage before decoding, then the
// validator, then the commit. Reads and the other attributes fall through to the data model.
class RuleAccess final : public AttributeAccessInterface {
public:
  RuleAccess() : AttributeAccessInterface(chip::MakeOptional(kPurifier), kVendor) {}
  CHIP_ERROR Read(const ConcreteReadAttributePath &, AttributeValueEncoder &) override {
    return CHIP_NO_ERROR;
  }
  CHIP_ERROR Write(const ConcreteDataAttributePath &path, AttributeValueDecoder &decoder) override {
    if (!ready || path.mAttributeId < kRule0 || path.mAttributeId >= kRule0 + AUTOCURVE_SLOTS)
      return CHIP_NO_ERROR;
    chip::Access::RequestPath access;
    access.cluster = path.mClusterId;
    access.endpoint = path.mEndpointId;
    access.requestType = chip::Access::RequestType::kAttributeWriteRequest;
    access.entityId = path.mAttributeId;
    if (chip::Access::GetAccessControl().Check(decoder.GetSubjectDescriptor(), access,
                                               chip::Access::Privilege::kManage) != CHIP_NO_ERROR)
      return CHIP_IM_GLOBAL_STATUS(UnsupportedAccess);
    uint32_t rule;
    ReturnErrorOnFailure(decoder.Decode(rule));
    if (!autocurve_rule_valid(rule))
      return CHIP_IM_GLOBAL_STATUS(ConstraintError);
    unsigned slot = path.mAttributeId - kRule0;
    {
      Locked locked;
      if (state.ctx[slot] != rule) {
        autocurve_state_t next = state;
        next.ctx[slot] = rule;
        Status status = commit(next);
        if (status != Status::Success)
          return CHIP_ERROR_IM_GLOBAL_STATUS_VALUE(status);
      }
    }
    auto val = esp_matter_uint32(rule);
    auto *attr = esp_matter::attribute::get(path.mEndpointId, kVendor, path.mAttributeId);
    esp_err_t err = attr ? esp_matter::attribute::set_val(attr, &val, false) : ESP_FAIL;
    if (err != ESP_OK && err != ESP_ERR_NOT_FINISHED)
      return CHIP_IM_GLOBAL_STATUS(Failure);
    return CHIP_NO_ERROR;
  }
};
RuleAccess rule_access;

// The vendor attributes 36 to 43 on EP1, created with the group and absent in safe mode.
bool vendor_attributes(node_t *node) {
  endpoint_t *ep = endpoint::get(node, kPurifier);
  cluster_t *vendor = ep ? esp_matter::cluster::get(ep, kVendor) : nullptr;
  using namespace vendor_contract::Attribute;
  if (!vendor ||
      !esp_matter::attribute::create(vendor, CurveDesired, ATTRIBUTE_FLAG_NONE,
                                     esp_matter_uint8(AUTOCURVE_DESIRED_NONE)) ||
      !esp_matter::attribute::create(vendor, CurveApplied, ATTRIBUTE_FLAG_NULLABLE,
                                     esp_matter_nullable_uint8(nullable<uint8_t>())) ||
      !esp_matter::attribute::create(vendor, CurvePending, ATTRIBUTE_FLAG_NONE,
                                     esp_matter_bool(false)) ||
      !esp_matter::attribute::create(vendor, CurveError, ATTRIBUTE_FLAG_NONE, esp_matter_uint8(0)))
    return false;
  for (unsigned i = 0; i < AUTOCURVE_SLOTS; ++i)
    if (!esp_matter::attribute::create(vendor, kRule0 + i, ATTRIBUTE_FLAG_WRITABLE,
                                       esp_matter_uint32(state.ctx[i])))
      return false;
  return true;
}

// An endpoint of the group: Descriptor with its tag, and its device type.
endpoint_t *base(node_t *node, uint16_t id, const DeviceType &type) {
  endpoint_t *ep = endpoint::create(node, ENDPOINT_FLAG_NONE, nullptr);
  if (!ep || endpoint::get_id(ep) != id)
    return nullptr;
  cluster::descriptor::config_t descriptor;
  cluster_t *cluster = cluster::descriptor::create(ep, &descriptor, CLUSTER_FLAG_SERVER);
  if (!cluster || cluster::descriptor::feature::tag_list::add(cluster) != ESP_OK ||
      endpoint::add_device_type(ep, type.id, type.revision) != ESP_OK)
    return nullptr;
  DataModel::Provider::SemanticTag tag;
  tag.namespaceID = AUTOCURVE_TAG_NAMESPACE;
  tag.tag = autocurve_tag_number(id);
  tag.label.SetValue(
      DataModel::Nullable<chip::CharSpan>(chip::CharSpan::fromCharString(autocurve_tag_label(id))));
  return endpoint::set_semantic_tags(ep, &tag, 1) == ESP_OK ? ep : nullptr;
}

bool selector(node_t *node, uint16_t id, autocurve_selector_t sel) {
  endpoint_t *ep = base(node, id, kSelectorDevice);
  if (!ep)
    return false;
  uint8_t value = autocurve_selector_value(&state, sel);
  // CurrentMode is the stored state's: created volatile before the cluster, which keeps it.
  cluster_t *cluster = esp_matter::cluster::create(ep, ModeSelect::Id, CLUSTER_FLAG_SERVER);
  if (!cluster || !esp_matter::attribute::create(cluster, ModeSelect::Attributes::CurrentMode::Id,
                                                 ATTRIBUTE_FLAG_NONE, esp_matter_uint8(value)))
    return false;
  cluster::mode_select::config_t config;
  // StandardNamespace is null by default.
  strncpy(config.description, autocurve_endpoint_name(id), sizeof(config.description) - 1);
  config.current_mode = value;
  if (cluster::mode_select::create(ep, &config, CLUSTER_FLAG_SERVER) != cluster)
    return false;
  command_t *change = esp_matter::command::get(cluster, ModeSelect::Commands::ChangeToMode::Id,
                                               COMMAND_FLAG_ACCEPTED);
  if (!change)
    return false;
  esp_matter::command::set_user_callback(
      change, [](const ConcreteCommandPath &path, chip::TLV::TLVReader &reader, void *opaque) {
        auto *handler = static_cast<CommandHandler *>(opaque);
        return handler ? command(path, reader, handler) : ESP_ERR_INVALID_ARG;
      });
  return true;
}

bool on_off(node_t *node, uint16_t id, autocurve_context_t which) {
  endpoint_t *ep = base(node, id, kSwitchDevice);
  if (!ep)
    return false;
  cluster::identify::config_t identify;
  cluster_t *cluster = cluster::identify::create(ep, &identify, CLUSTER_FLAG_SERVER);
  if (!cluster || !cluster::identify::command::create_trigger_effect(cluster))
    return false;
  // Scenes before Groups: the two are tied together once, when they start.
  cluster::scenes_management::config_t scenes;
  scenes.scene_table_size = CONFIG_ESP_MATTER_SCENES_TABLE_SIZE;
  cluster = cluster::scenes_management::create(ep, &scenes, CLUSTER_FLAG_SERVER);
  if (!cluster || !cluster::scenes_management::command::create_copy_scene(cluster))
    return false;
  cluster::groups::config_t groups;
  if (!cluster::groups::create(ep, &groups, CLUSTER_FLAG_SERVER))
    return false;
  // OnOff and StartUpOnOff are the stored state's, created volatile before the cluster: the
  // On/Off server then applies no start-up behaviour of its own and esp-matter stores neither.
  bool on = autocurve_switch_value(&state, which);
  uint8_t policy = autocurve_policy_value(&state, which);
  nullable<uint8_t> start_up =
      policy == AUTOCURVE_POLICY_NULL ? nullable<uint8_t>() : nullable<uint8_t>(policy);
  cluster = esp_matter::cluster::create(ep, OnOff::Id, CLUSTER_FLAG_SERVER);
  if (!cluster ||
      !esp_matter::attribute::create(cluster, OnOff::Attributes::OnOff::Id, ATTRIBUTE_FLAG_NONE,
                                     esp_matter_bool(on)) ||
      !esp_matter::attribute::create(cluster, OnOff::Attributes::StartUpOnOff::Id,
                                     ATTRIBUTE_FLAG_WRITABLE | ATTRIBUTE_FLAG_NULLABLE,
                                     esp_matter_nullable_enum8(start_up)))
    return false;
  cluster::on_off::config_t config;
  config.on_off = on;
  cluster::on_off::feature::lighting::config_t lighting;
  lighting.global_scene_control = true;
  lighting.start_up_on_off = start_up;
  // esp-matter's legacy data model creates Off only; On and Toggle come with its endpoint helpers,
  // which these endpoints do not use. The composition check expects all three.
  return cluster::on_off::create(ep, &config, CLUSTER_FLAG_SERVER) == cluster &&
         cluster::on_off::command::create_on(cluster) &&
         cluster::on_off::command::create_toggle(cluster) &&
         cluster::on_off::feature::lighting::add(cluster, &lighting) == ESP_OK;
}

void build_options() {
  ModeOption *option = options;
  for (unsigned s = 0; s < AUTOCURVE_SEL_NONE; ++s) {
    auto sel = static_cast<autocurve_selector_t>(s);
    first[s] = option;
    for (uint8_t m = 0; m < autocurve_selector_count(sel); ++m, ++option) {
      option->label = chip::CharSpan::fromCharString(autocurve_mode_label(sel, m));
      option->mode = m;
    }
  }
}
} // namespace

bool create(node_t *node) {
  if (!enter()) {
    in_safe = true;
    ESP_LOGW(TAG, "Safe mode: endpoints 6 to 12 are left out until the power goes");
    return true;
  }
  if (!autocurve_store_load(&store, &state)) {
    // Nothing was created: safe mode on this boot already, and on the next ones.
    autocurve_safe_fail(&safe_rtc);
    (void)esp_timer_stop(supervisor);
    in_safe = true;
    ESP_LOGE(TAG, "Profile state unreadable: EP 6-12 off");
    return true;
  }
  char skip[AUTOCURVE_SKIP_MAX];
  (void)autocurve_store_skip_take(skip);
  autocurve_state_t booted = state;
  if (autocurve_boot_policies(&booted, skip, esp_app_get_description()->version) &&
      commit(booted) != Status::Success)
    ESP_LOGE(TAG, "StartUpOnOff not applied: not stored");
  build_options();
  // Each endpoint is created once. Its CurrentMode, OnOff and StartUpOnOff are created volatile
  // before the cluster helper, which finds them and keeps them, saying so in one warning each
  // ("Attribute 0x3 on cluster 0x50 already exists", 0x0 and 0x4003 on 0x6): 14 lines a start
  // about what is meant. esp-matter's data_model tag is quieted for these endpoints only; its
  // errors still show. Builds without per-tag levels (the release) keep the warnings.
#if CONFIG_LOG_DYNAMIC_LEVEL_CONTROL
  esp_log_level_t was = esp_log_level_get("data_model");
  esp_log_level_set("data_model", ESP_LOG_ERROR);
#endif
  for (uint16_t id = AUTOCURVE_EP_FIRST; id <= AUTOCURVE_EP_LAST; ++id) {
    autocurve_context_t which;
    autocurve_selector_t sel = autocurve_selector_at(id);
    if (!(sel != AUTOCURVE_SEL_NONE         ? selector(node, id, sel)
          : autocurve_switch_at(id, &which) ? on_off(node, id, which)
                                            : false)) {
      ESP_LOGE(TAG, "Endpoint %u could not be created", id);
      fail("EP 6-12 not created");
    }
  }
#if CONFIG_LOG_DYNAMIC_LEVEL_CONTROL
  esp_log_level_set("data_model", was);
#endif
  if (!vendor_attributes(node) ||
      !AttributeAccessInterfaceRegistry::Instance().Register(&startup_access) ||
      !AttributeAccessInterfaceRegistry::Instance().Register(&rule_access))
    fail("EP 6-12 not created");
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
    fail("EP 6-12 not as created");
  /* The Away and Night switches (endpoints 8 and 9) are not shown to controllers: Apple Home
   * lists them as two power sockets, which say nothing about what they do.
   * They are created and checked as before, then disabled: they leave the PartsList and the
   * endpoint list, and the ids of 10 to 12 stay. The two contexts stay in the firmware and the
   * schedule rules still switch them. */
  for (uint16_t id = AUTOCURVE_EP_FIRST; id <= AUTOCURVE_EP_LAST; ++id) {
    autocurve_context_t which;
    endpoint_t *ep = autocurve_switch_at(id, &which) ? endpoint::get(node::get(), id) : nullptr;
    if (ep && endpoint::disable(ep) != ESP_OK)
      ESP_LOGW(TAG, "Endpoint %u could not be hidden", id);
  }
  (void)esp_timer_stop(supervisor);
  autocurve_safe_done(&safe_rtc);
  Locked locked;
  autocurve_link_group_started();
}

bool safe() { return in_safe; }

namespace {
purifier_schedule_clock_t rule_clock;
bool recovered;

// Publishes the switches of `before` that changed in the state, without the attribute callback.
void publish_switches(const autocurve_state_t &before) {
  for (uint16_t id = AUTOCURVE_EP_FIRST; id <= AUTOCURVE_EP_LAST; ++id) {
    autocurve_context_t which;
    if (autocurve_selector_at(id) != AUTOCURVE_SEL_NONE || !autocurve_switch_at(id, &which))
      continue;
    bool on = autocurve_switch_value(&state, which);
    if (on == autocurve_switch_value(&before, which))
      continue;
    auto value = esp_matter_bool(on);
    (void)esp_matter::attribute::report(id, OnOff::Id, OnOff::Attributes::OnOff::Id, &value);
  }
}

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
    bool changed = false;
    for (unsigned i = 0; i < 2; ++i)
      if (action[i])
        changed |= autocurve_switch_apply(&next, static_cast<autocurve_context_t>(i),
                                          action[i] == 1, mark);
    if (!changed)
      return;
    if (commit(next) != Status::Success) {
      ESP_LOGE(TAG, "Context rule not stored");
      return;
    }
    autocurve_link_switch_changed(before.f_away, before.f_night, now_ms());
  }
  publish_switches(before);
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
  publish_switches(before);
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
}

bool attrs(autocurve_attrs_t *out) {
  if (!ready || !out)
    return false;
  Locked locked;
  *out = autocurve_link_attrs(now_ms(), store.degraded);
  return true;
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

bool owns(uint16_t endpoint) {
  return ready && endpoint >= AUTOCURVE_EP_FIRST && endpoint <= AUTOCURVE_EP_LAST;
}

ModeOptions modes(chip::EndpointId endpoint) {
  autocurve_selector_t sel = autocurve_selector_at(endpoint);
  if (!owns(endpoint) || sel == AUTOCURVE_SEL_NONE)
    return ModeOptions();
  return ModeOptions(first[sel], first[sel] + autocurve_selector_count(sel));
}

Status mode(chip::EndpointId endpoint, uint8_t mode, const ModeOption **option) {
  autocurve_selector_t sel = autocurve_selector_at(endpoint);
  if (!owns(endpoint) || sel == AUTOCURVE_SEL_NONE || mode >= autocurve_selector_count(sel) ||
      !option)
    return Status::InvalidCommand;
  *option = first[sel] + mode;
  return Status::Success;
}

esp_err_t command(const ConcreteCommandPath &path, chip::TLV::TLVReader &reader,
                  CommandHandler *handler) {
  Status status = Status::UnsupportedCommand;
  autocurve_selector_t sel = autocurve_selector_at(path.mEndpointId);
  if (path.mClusterId == ModeSelect::Id &&
      path.mCommandId == ModeSelect::Commands::ChangeToMode::Id && sel != AUTOCURVE_SEL_NONE) {
    // Manage, checked here: the cluster declares Operate (docs/AUTO_CURVE.md).
    chip::Access::RequestPath access;
    access.cluster = path.mClusterId;
    access.endpoint = path.mEndpointId;
    access.requestType = chip::Access::RequestType::kCommandInvokeRequest;
    access.entityId = path.mCommandId;
    ModeSelect::Commands::ChangeToMode::DecodableType request;
    const ModeOption *option;
    if (chip::Access::GetAccessControl().Check(handler->GetSubjectDescriptor(), access,
                                               chip::Access::Privilege::kManage) != CHIP_NO_ERROR)
      status = Status::UnsupportedAccess;
    else if (DataModel::Decode(reader, request) != CHIP_NO_ERROR)
      status = Status::InvalidCommand;
    else if ((status = mode(path.mEndpointId, request.newMode, &option)) == Status::Success) {
      Locked locked;
      autocurve_state_t next = state;
      bool changed;
      (void)autocurve_selector_apply(&next, sel, request.newMode, &changed);
      if (changed && (status = commit(next)) == Status::Success) {
        autocurve_link_edit();
        auto value = esp_matter_uint8(request.newMode);
        (void)esp_matter::attribute::report(path.mEndpointId, ModeSelect::Id,
                                            ModeSelect::Attributes::CurrentMode::Id, &value);
      }
    }
  }
  handler->AddStatus(path, status);
  // Answered here: the default handler must not write CurrentMode a second time.
  return ESP_FAIL;
}

esp_err_t attribute(esp_matter::attribute::callback_type_t type, uint16_t endpoint,
                    uint32_t cluster, uint32_t id, esp_matter_attr_val_t *value) {
  autocurve_context_t which;
  if (type != esp_matter::attribute::PRE_UPDATE || cluster != OnOff::Id ||
      id != OnOff::Attributes::OnOff::Id || !autocurve_switch_at(endpoint, &which))
    return ESP_OK;
  // Every path of the server that changes OnOff (commands, scenes, OnWithTimedOff and its
  // expiry) arrives here, and only when the value changes: it is stored first, or refused.
  Locked locked;
  autocurve_state_t next = state;
  bool away = state.f_away, night = state.f_night;
  if (!autocurve_switch_apply(&next, which, value->val.b, mark_now()))
    return ESP_OK;
  if (commit(next) != Status::Success)
    return ESP_FAIL;
  autocurve_link_switch_changed(away, night, now_ms());
  return ESP_OK;
}
} // namespace matter_autocurve

extern "C" void autocurve_ota_target(const char *version) {
  if (matter_autocurve::ready && !matter_autocurve::resetting &&
      !autocurve_store_skip_write(&matter_autocurve::store, version))
    ESP_LOGW(matter_autocurve::TAG, "The start-up policies will apply after this update");
}
