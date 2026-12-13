#include "admin_arm.h"

bool admin_arm_set(admin_arm_t *arm, bool case_admin, uint8_t fabric, uint64_t subject,
                   uint64_t now_ms) {
  if (!arm || !case_admin || fabric == 0 || subject == 0)
    return false;
  arm->fabric = fabric;
  arm->subject = subject;
  arm->until_ms = now_ms + ADMIN_ARM_MS;
  return true;
}

bool admin_arm_take(admin_arm_t *arm, bool case_admin, uint8_t fabric, uint64_t subject,
                    uint64_t now_ms, bool timed) {
  if (!arm || !case_admin || !timed || arm->fabric == 0 || fabric != arm->fabric ||
      subject != arm->subject || now_ms >= arm->until_ms)
    return false;
  arm->fabric = 0;
  arm->subject = 0;
  arm->until_ms = 0;
  return true;
}
