#pragma once
/* How a newly installed image earns its place: the application's own check, because the
 * bootloader on the unit is the manufacturer's and nothing is assumed of it beyond the slot it
 * selects. boot_health.c binds the state machine of boot_health_core.c to the unit.
 * docs/BOOT_HEALTH.md. */
#include "boot_health_core.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The first statement of app_main(). */
void boot_health_begin(void);
/* After storage_map_init_system() succeeded. */
void boot_health_storage_ready(void);
/* The running image is still on trial. */
bool boot_health_pending(void);
/* The running image is on trial and the unit may still go back to the other one: nothing may be
 * written that the other image could not read. False once the other slot was found to hold
 * nothing bootable. */
bool boot_health_may_return(void);
/* The running image is on trial, a way back was looked for and not taken: it keeps running, and
 * is confirmed if it ever shows what a trial asks for. */
bool boot_health_kept(void);
/* The first start of an image that the manufacturer's application installed: that application ran
 * since this project's last did. */
bool boot_health_from_stock(void);
/* Once a second of the main loop while the image is on trial, with what the start has shown:
 * confirms the image, or at a deadline restarts or gives the unit back. Returns what is missing;
 * at a deadline it returns only when the image is kept. */
boot_health_wait_t boot_health_tick(const boot_health_evidence_t *evidence, unsigned seconds);
/* The running image cannot work at all in this start. Returns only when the image is kept. */
void boot_health_fail(void);
/* For the owner's request to go to the other application slot: what it holds, judged by
 * boot_health_core_other(). Hashes the slot (about a second). `version` (33 bytes) receives the
 * version text of its image, printable ASCII. */
boot_health_other_t boot_health_other(char *version);
/* Writes otadata so that the bootloader starts the other slot at the next start, as the way back
 * of the check does; true once read back. Only after boot_health_other() admitted it. `stock`:
 * the record then no longer names this image as confirmed. */
bool boot_health_select_other(bool stock);
/* For the owner: "confirmed" once the confirmation succeeded (the bootloader told, the record
 * written and read back), or "trial-" or "kept-" with what is missing: "local", "network",
 * "request", or "confirming" when nothing is missing and the confirmation has not succeeded. */
const char *boot_health_report(void);

#ifdef __cplusplus
}
#endif
