#pragma once
/* Operating Profiles on the purifier endpoint. See docs/OPERATING_PROFILES.md. */
#ifdef __cplusplus
#include <esp_matter.h>
namespace matter_autocurve {
bool create(esp_matter::node_t *node);
/* Check the registered server after esp_matter::start.
 * A failure restarts the unit into safe mode and does not return. */
void started();
/* Safe mode on this boot: the group does not exist, and the host behaves as one that is not
 * eligible (H2): EP1 as before, no sets, no conditional commands. */
bool safe();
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
bool composition_ok();
} // namespace matter_autocurve

extern "C" {
#endif

/* Both OTA paths, after the signature check and before the boot partition changes: the version
 * of the target, so its first boot skips the StartUpContext policies. Best effort. */
void autocurve_ota_target(const char *version);

#ifdef __cplusplus
}
#endif
