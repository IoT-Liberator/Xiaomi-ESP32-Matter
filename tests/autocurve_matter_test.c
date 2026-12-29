#include "autocurve_matter.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
  autocurve_state_t s;
  autocurve_defaults(&s);
  autocurve_revise(&s, true);
  s.f_away = s.f_night = true;
  s.sou_away = 2;
  autocurve_revise(&s, false);

  /* Boot: the policies apply and revise, unless the one-time key names the running image. */
  s.sou_night = 0; /* Night is on: off at boot */
  autocurve_state_t boot = s;
  assert(autocurve_boot_policies(&boot, "1.2.3", "1.2.3") == 0);
  assert(!memcmp(&boot, &s, sizeof(s)));
  uint16_t rev = s.set[1].rev;
  assert(autocurve_boot_policies(&boot, "1.2.2", "1.2.3") == 3); /* Away toggles, Night off */
  assert(!boot.f_away && !boot.f_night && boot.t_night == AUTOCURVE_T_UNKNOWN);
  assert(boot.t_away == AUTOCURVE_T_UNKNOWN && boot.set[1].rev == rev + 1);
  boot = s;
  assert(autocurve_boot_policies(&boot, "", "1.2.3") == 3);
  boot = s;
  assert(autocurve_boot_policies(&boot, NULL, "1.2.3") == 3);
  boot = s;
  assert(autocurve_boot_policies(&boot, "1.2.3", NULL) == 3);
  /* Nothing to change: no revision. */
  boot = s;
  boot.sou_away = boot.sou_night = AUTOCURVE_POLICY_NULL;
  rev = boot.set[0].rev;
  assert(autocurve_boot_policies(&boot, NULL, NULL) == 0 && boot.set[0].rev == rev);
  assert(autocurve_state_valid(&s));

  puts("autocurve_matter_test: ok");
  return 0;
}
