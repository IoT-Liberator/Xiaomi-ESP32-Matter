#include "miot_lifecycle.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
  miot_lifecycle_t s = {0};
  assert(miot_lifecycle_take(&s, 0) == MIOT_LIFE_NONE);
  assert(!miot_lifecycle_reserve(&s, MIOT_LIFE_NONE, 0));
  assert(!miot_lifecycle_reserve(&s, (miot_lifecycle_action_t)4, 0));
  assert(miot_lifecycle_reserve(&s, MIOT_LIFE_REBOOT, 100));
  assert(!miot_lifecycle_reserve(&s, MIOT_LIFE_REBOOT, 101));
  assert(miot_lifecycle_take(&s, 5000) == MIOT_LIFE_NONE); // Never execute before ACK.
  miot_lifecycle_finish(&s, true);
  assert(miot_lifecycle_take(&s, 4099) == MIOT_LIFE_NONE);
  assert(miot_lifecycle_take(&s, 4100) == MIOT_LIFE_REBOOT);
  assert(miot_lifecycle_take(&s, 4101) == MIOT_LIFE_NONE);
  assert(!miot_lifecycle_reserve(&s, MIOT_LIFE_COMMISSION, 30099));
  assert(miot_lifecycle_reserve(&s, MIOT_LIFE_COMMISSION, 30100));
  miot_lifecycle_finish(&s, false);
  assert(miot_lifecycle_take(&s, 40000) == MIOT_LIFE_NONE); // Failed ACK cancels action.
  assert(miot_lifecycle_reserve(&s, MIOT_LIFE_COMMISSION, 60100));
  miot_lifecycle_finish(&s, true);
  assert(miot_lifecycle_take(&s, 60349) == MIOT_LIFE_NONE);
  assert(miot_lifecycle_take(&s, 60350) == MIOT_LIFE_COMMISSION);
  /* A factory reset soon after a pairing request, not while that one is still to run, and
   * nothing else that soon. */
  s = (miot_lifecycle_t){0};
  assert(miot_lifecycle_reserve(&s, MIOT_LIFE_COMMISSION, 1000));
  miot_lifecycle_finish(&s, true);
  assert(!miot_lifecycle_reserve(&s, MIOT_LIFE_FACTORY_RESET, 1100));
  assert(miot_lifecycle_take(&s, 1250) == MIOT_LIFE_COMMISSION);
  assert(!miot_lifecycle_reserve(&s, MIOT_LIFE_COMMISSION, 9000));
  assert(!miot_lifecycle_reserve(&s, MIOT_LIFE_REBOOT, 9000));
  assert(miot_lifecycle_reserve(&s, MIOT_LIFE_FACTORY_RESET, 9000));
  miot_lifecycle_finish(&s, true);
  assert(miot_lifecycle_take(&s, 13000) == MIOT_LIFE_FACTORY_RESET);
  assert(!miot_lifecycle_reserve(&s, MIOT_LIFE_FACTORY_RESET, 14000));
  s = (miot_lifecycle_t){0};
  assert(miot_lifecycle_reserve(&s, MIOT_LIFE_FACTORY_RESET, UINT32_MAX - 2000));
  miot_lifecycle_finish(&s, true);
  assert(miot_lifecycle_take(&s, 1998) == MIOT_LIFE_NONE);
  assert(miot_lifecycle_take(&s, 1999) == MIOT_LIFE_FACTORY_RESET);
  puts("Lifecycle state tests passed");
}
