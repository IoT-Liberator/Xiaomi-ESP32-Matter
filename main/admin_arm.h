#pragma once
/* The arm step in front of a destructive or secret-revealing vendor command
 * (docs/LIFECYCLE_RECOVERY.md, "Authenticated administration"): the same CASE administrator arms
 * and, within 30 seconds, confirms with a timed invoke. One arm admits one confirmation. Pure, so
 * that the decision is host-tested (tests/admin_arm_test.c); the access check itself is the SDK's.
 */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ADMIN_ARM_MS 30000u

typedef struct {
  uint8_t fabric;   /* 0: not armed */
  uint64_t subject; /* the node id that armed */
  uint64_t until_ms;
} admin_arm_t;

/* Who asks: a CASE session (`case_admin` also says it has Administer on the path) of `fabric`,
 * for node `subject`. False when that is not an armable administrator. */
bool admin_arm_set(admin_arm_t *arm, bool case_admin, uint8_t fabric, uint64_t subject,
                   uint64_t now_ms);
/* True, and the arm is spent, only for the administrator that armed, before the arm expired,
 * in a timed invoke. Anything else leaves the arm as it is. */
bool admin_arm_take(admin_arm_t *arm, bool case_admin, uint8_t fabric, uint64_t subject,
                    uint64_t now_ms, bool timed);

#ifdef __cplusplus
}
#endif
