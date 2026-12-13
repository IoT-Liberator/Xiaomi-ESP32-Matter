#pragma once
/* The Matter endpoints 6 to 12 of the Auto curve profiles (docs/AUTO_CURVE.md, "Matter
 * endpoints"), in the image whose MCU runs this project's firmware only (CONFIG_MCU_MIIO_EXT).
 * matter_runtime.cpp creates them through create() after endpoint 5 and before esp_matter::start,
 * and hands them their commands and attribute changes. */
#ifdef __cplusplus
#include <app/CommandHandler.h>
#include <app/ConcreteCommandPath.h>
#include <app/clusters/mode-select-server/supported-modes-manager.h>
#include <esp_matter.h>
extern "C" {
#include "autocurve_sync.h"
}

namespace matter_autocurve {
using ModeOption = chip::app::Clusters::ModeSelect::Structs::ModeOptionStruct::Type;
using ModeOptions = chip::app::Clusters::ModeSelect::SupportedModesManager::ModeOptionsProvider;

/* Loads the state, applies the StartUpOnOff policies once and creates the endpoints in order,
 * under the supervisor of the safe mode (docs/AUTO_CURVE.md, "Safe mode"). In safe mode, or with
 * a state that cannot be read, leaves them out (the base node runs alone) and returns true. A
 * failure restarts the unit into safe mode and does not return. */
bool create(esp_matter::node_t *node);
/* After esp_matter::start succeeded: the check of the start (server, endpoints, composition).
 * A failure restarts the unit into safe mode and does not return. */
void started();
/* Safe mode on this boot: the group does not exist, and the host behaves as one that is not
 * eligible (H2): EP1 as before, no sets, no conditional commands. */
bool safe();
/* The EP1 vendor attributes 36 to 39 now; false when they do not exist (safe mode). */
bool attrs(autocurve_attrs_t *out);
/* Each report cycle of EP1: the recovery of the context rules once UTC and the local time are
 * known, then the rules due at each new local minute (minutes since the CHIP epoch, local). */
void tick(bool local_valid, uint64_t local_minute);
/* A write of FanMode = Auto on EP1 (docs/AUTO_CURVE.md, "FanMode Auto"). Today: the caller does
 * what it did before. Busy: no effect. Done: accepted, the readback publishes the result. */
enum class FanAuto { Today, Busy, Done };
FanAuto fan_auto();
/* The power and mode action of a schedule rule (docs/AUTO_CURVE.md, "Program actions"): in S2 and
 * S3 one conditional SetIfGen, otherwise power then mode, each tried once; nothing is sent after
 * `expires` (esp_timer milliseconds). */
bool program(bool on, uint8_t mode, uint64_t expires);
/* The first step of the factory reset, also in safe mode: the default record replaces the profile
 * state and `su_skip` is erased; from then on nothing of the state is stored on this boot. False:
 * not erased, the caller refuses the reset. */
bool factory_reset();
/* EP2's AverageMeasuredValue: the MCU's 60 s PM2.5 mean from a CurveState of the last 25 s. */
bool pm_average(float *out);
/* A start admitted by fan_auto is not yet read back: power and mode mutations on EP1 get Busy. */
bool start_busy();
/* S3: Sleep is published as FanMode Auto. */
bool sleep_is_auto();
/* The reported mode (0 Auto, 1 Sleep, ...) came from a context switch: never manual. */
bool context_mode(uint8_t mode);
/* At least one context rule is enabled: it needs the local time (docs/SERVICE_LIFECYCLE.md). */
bool rules_active();
/* matter_autocurve_check.cpp: the start succeeded and the group shows a client the composition
 * of matter_autocurve_composition.h. Takes the stack lock. */
bool composition_ok();
/* Whether an endpoint is one of the group, created on this boot. */
bool owns(uint16_t endpoint);
ModeOptions modes(chip::EndpointId endpoint);
chip::Protocols::InteractionModel::Status mode(chip::EndpointId endpoint, uint8_t mode,
                                               const ModeOption **option);
/* ChangeToMode on a selector (its own command callback): Manage, then the mode, then the
 * commit. Answers itself. */
esp_err_t command(const chip::app::ConcreteCommandPath &path, chip::TLV::TLVReader &reader,
                  chip::app::CommandHandler *handler);
/* The node's attribute callback for an endpoint of the group. */
esp_err_t attribute(esp_matter::attribute::callback_type_t type, uint16_t endpoint,
                    uint32_t cluster, uint32_t id, esp_matter_attr_val_t *value);
} // namespace matter_autocurve

extern "C" {
#endif

/* Both OTA paths, after the signature check and before the boot partition changes: the version
 * of the target, so its first boot skips the StartUpOnOff policies. Best effort. */
void autocurve_ota_target(const char *version);

#ifdef __cplusplus
}
#endif
