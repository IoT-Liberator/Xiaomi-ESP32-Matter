#include "admin_arm.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
  admin_arm_t arm = {0};
  /* Nothing armed: nothing admitted. */
  assert(!admin_arm_take(&arm, true, 1, 77, 0, true));
  /* Only a CASE administrator of a real fabric and node can arm. */
  assert(!admin_arm_set(&arm, false, 1, 77, 1000));
  assert(!admin_arm_set(&arm, true, 0, 77, 1000));
  assert(!admin_arm_set(&arm, true, 1, 0, 1000));
  assert(arm.fabric == 0);
  assert(admin_arm_set(&arm, true, 1, 77, 1000));
  /* Not admitted, and the arm stays: not an administrator, not timed, another fabric, another
   * node of the same fabric. */
  assert(!admin_arm_take(&arm, false, 1, 77, 2000, true));
  assert(!admin_arm_take(&arm, true, 1, 77, 2000, false));
  assert(!admin_arm_take(&arm, true, 2, 77, 2000, true));
  assert(!admin_arm_take(&arm, true, 1, 78, 2000, true));
  /* The same administrator, timed, inside the 30 s: admitted once. */
  assert(admin_arm_take(&arm, true, 1, 77, 2000, true));
  assert(!admin_arm_take(&arm, true, 1, 77, 2001, true));
  /* Expiry: the last millisecond is out. */
  assert(admin_arm_set(&arm, true, 1, 77, 5000));
  assert(admin_arm_take(&arm, true, 1, 77, 5000 + ADMIN_ARM_MS - 1, true));
  assert(admin_arm_set(&arm, true, 1, 77, 5000));
  assert(!admin_arm_take(&arm, true, 1, 77, 5000 + ADMIN_ARM_MS, true));
  /* A second arm by another administrator replaces the first. */
  assert(admin_arm_set(&arm, true, 1, 77, 9000));
  assert(admin_arm_set(&arm, true, 3, 99, 9001));
  assert(!admin_arm_take(&arm, true, 1, 77, 9002, true));
  assert(admin_arm_take(&arm, true, 3, 99, 9002, true));
  puts("admin arm: ok");
  return 0;
}
