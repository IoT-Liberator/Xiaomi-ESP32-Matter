#include "autocurve_matter.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
  autocurve_state_t s;
  autocurve_defaults(&s);
  autocurve_revise(&s, true);
  autocurve_context_t which;

  /* The endpoints: selectors on 6, 7, 10, 11, 12; switches on 8 and 9; nothing elsewhere. */
  const autocurve_selector_t sel[] = {AUTOCURVE_SEL_HOME,  AUTOCURVE_SEL_NIGHT, AUTOCURVE_SEL_NONE,
                                      AUTOCURVE_SEL_NONE,  AUTOCURVE_SEL_AWAY,  AUTOCURVE_SEL_GAMMA,
                                      AUTOCURVE_SEL_OFFSET};
  const uint8_t tags[] = {1, 2, 1, 2, 3, 4, 5};
  for (uint16_t ep = 6; ep <= 12; ++ep) {
    assert(autocurve_selector_at(ep) == sel[ep - 6]);
    assert(autocurve_switch_at(ep, &which) == (ep == 8 || ep == 9));
    assert(autocurve_endpoint_name(ep) && autocurve_tag_label(ep));
    assert(autocurve_tag_number(ep) == tags[ep - 6]);
  }
  assert(autocurve_switch_at(8, &which) && which == AUTOCURVE_AWAY);
  assert(autocurve_switch_at(9, &which) && which == AUTOCURVE_NIGHT);
  assert(!strcmp(autocurve_endpoint_name(6), "Auto profile: home"));
  assert(!strcmp(autocurve_tag_label(12), "offset"));
  for (unsigned i = 0; i < 4; ++i) {
    uint16_t ep = (uint16_t[]){0, 1, 5, 13}[i];
    assert(autocurve_selector_at(ep) == AUTOCURVE_SEL_NONE && !autocurve_switch_at(ep, &which));
    assert(!autocurve_endpoint_name(ep) && !autocurve_tag_label(ep) && !autocurve_tag_number(ep));
  }

  /* The mode tables. */
  assert(autocurve_selector_count(AUTOCURVE_SEL_HOME) == 4);
  assert(autocurve_selector_count(AUTOCURVE_SEL_AWAY) == 4);
  assert(autocurve_selector_count(AUTOCURVE_SEL_NIGHT) == 3);
  assert(autocurve_selector_count(AUTOCURVE_SEL_GAMMA) == 10);
  assert(autocurve_selector_count(AUTOCURVE_SEL_OFFSET) == 13);
  assert(autocurve_selector_count(AUTOCURVE_SEL_NONE) == 0);
  assert(!strcmp(autocurve_mode_label(AUTOCURVE_SEL_HOME, 3), "Custom"));
  assert(!strcmp(autocurve_mode_label(AUTOCURVE_SEL_AWAY, 2), "Sensitive"));
  assert(!strcmp(autocurve_mode_label(AUTOCURVE_SEL_NIGHT, 1), "Quiet"));
  assert(!strcmp(autocurve_mode_label(AUTOCURVE_SEL_GAMMA, 4), "1.00"));
  assert(!strcmp(autocurve_mode_label(AUTOCURVE_SEL_OFFSET, 0), "-20"));
  assert(!strcmp(autocurve_mode_label(AUTOCURVE_SEL_OFFSET, 12), "+40"));
  assert(!autocurve_mode_label(AUTOCURVE_SEL_NIGHT, 3));
  assert(!autocurve_mode_label(AUTOCURVE_SEL_GAMMA, 10));
  assert(!autocurve_mode_label(AUTOCURVE_SEL_NONE, 0));
  /* The gamma labels are the table. */
  for (uint8_t i = 0; i < AUTOCURVE_GAMMA_STEPS; ++i) {
    char text[8];
    snprintf(text, sizeof(text), "%u.%02u", autocurve_gamma_table[i] / 100,
             autocurve_gamma_table[i] % 100);
    assert(!strcmp(autocurve_mode_label(AUTOCURVE_SEL_GAMMA, i), text));
  }
  for (uint8_t i = 0; i < AUTOCURVE_OFFSET_STEPS; ++i) {
    char text[8];
    int offset = -20 + 5 * i;
    snprintf(text, sizeof(text), offset > 0 ? "+%d" : "%d", offset);
    assert(!strcmp(autocurve_mode_label(AUTOCURVE_SEL_OFFSET, i), text));
  }

  /* Selector values are the state's fields. */
  assert(autocurve_selector_value(&s, AUTOCURVE_SEL_HOME) == s.home);
  assert(autocurve_selector_value(&s, AUTOCURVE_SEL_NIGHT) == s.night);
  assert(autocurve_selector_value(&s, AUTOCURVE_SEL_AWAY) == s.away);
  assert(autocurve_selector_value(&s, AUTOCURVE_SEL_GAMMA) == s.gamma_index);
  assert(autocurve_selector_value(&s, AUTOCURVE_SEL_OFFSET) == s.offset_index);
  assert(autocurve_selector_value(&s, AUTOCURVE_SEL_NONE) == 0);

  /* A home profile change revises the auto set only. */
  bool changed;
  uint16_t auto_rev = s.set[0].rev, sleep_rev = s.set[1].rev;
  assert(autocurve_selector_apply(&s, AUTOCURVE_SEL_HOME, AUTOCURVE_DAY_SILENT, &changed));
  assert(changed && s.home == AUTOCURVE_DAY_SILENT);
  assert(s.set[0].rev == auto_rev + 1 && s.set[1].rev == sleep_rev);
  assert(s.set[0].params.gamma_x100 == 160);
  /* The same value: no change, no revision. */
  assert(autocurve_selector_apply(&s, AUTOCURVE_SEL_HOME, AUTOCURVE_DAY_SILENT, &changed));
  assert(!changed && s.set[0].rev == auto_rev + 1);
  /* Outside the table: refused, the state unchanged. */
  autocurve_state_t before = s;
  assert(!autocurve_selector_apply(&s, AUTOCURVE_SEL_NIGHT, 3, &changed) && !changed);
  assert(!autocurve_selector_apply(&s, AUTOCURVE_SEL_GAMMA, 10, &changed));
  assert(!autocurve_selector_apply(&s, AUTOCURVE_SEL_OFFSET, 13, &changed));
  assert(!autocurve_selector_apply(&s, AUTOCURVE_SEL_NONE, 0, &changed));
  assert(!memcmp(&s, &before, sizeof(s)));
  /* The Custom gamma changes no set while no set uses Custom; then it does. */
  assert(autocurve_selector_apply(&s, AUTOCURVE_SEL_GAMMA, 9, &changed) && changed);
  assert(s.gamma_index == 9 && s.set[0].rev == auto_rev + 1);
  assert(autocurve_selector_apply(&s, AUTOCURVE_SEL_HOME, AUTOCURVE_DAY_CUSTOM, &changed));
  assert(s.set[0].params.gamma_x100 == 200 && s.set[0].rev == auto_rev + 2);
  assert(autocurve_selector_apply(&s, AUTOCURVE_SEL_OFFSET, 12, &changed) && changed);
  assert(s.set[0].params.offset == 40 && s.set[0].rev == auto_rev + 3);
  /* The away profile counts only while Away is on. */
  assert(autocurve_selector_apply(&s, AUTOCURVE_SEL_AWAY, AUTOCURVE_DAY_STANDARD, &changed));
  assert(s.away == AUTOCURVE_DAY_STANDARD && s.set[0].rev == auto_rev + 3);
  assert(autocurve_selector_apply(&s, AUTOCURVE_SEL_NIGHT, AUTOCURVE_NIGHT_BALANCED, &changed));
  assert(s.set[1].rev == sleep_rev + 1 && s.set[1].params.cap == 3);

  /* Switches: Away on takes the away profile into the auto set, with the mark. */
  assert(!autocurve_switch_value(&s, AUTOCURVE_AWAY));
  assert(autocurve_switch_apply(&s, AUTOCURVE_AWAY, true, 1234567));
  assert(s.f_away && s.t_away == 1234567 && autocurve_switch_value(&s, AUTOCURVE_AWAY));
  assert(s.set[0].rev == auto_rev + 4 && s.set[0].profile == AUTOCURVE_DAY_STANDARD);
  assert(s.set[1].rev == sleep_rev + 2 && s.set[1].f_away); /* the snapshot names the switches */
  /* The same value: nothing, not even the mark. */
  assert(!autocurve_switch_apply(&s, AUTOCURVE_AWAY, true, 99));
  assert(s.t_away == 1234567 && s.set[0].rev == auto_rev + 4);
  assert(autocurve_switch_apply(&s, AUTOCURVE_NIGHT, true, AUTOCURVE_T_UNKNOWN));
  assert(s.f_night && s.t_night == AUTOCURVE_T_UNKNOWN &&
         autocurve_switch_value(&s, AUTOCURVE_NIGHT));

  /* StartUpOnOff: null, 0, 1, 2; anything else refused. */
  assert(autocurve_policy_value(&s, AUTOCURVE_AWAY) == AUTOCURVE_POLICY_NULL);
  assert(autocurve_policy_apply(&s, AUTOCURVE_AWAY, 2) && s.sou_away == 2);
  assert(autocurve_policy_apply(&s, AUTOCURVE_NIGHT, 0) && s.sou_night == 0);
  assert(autocurve_policy_value(&s, AUTOCURVE_NIGHT) == 0);
  assert(!autocurve_policy_apply(&s, AUTOCURVE_NIGHT, 3) && s.sou_night == 0);
  assert(!autocurve_policy_apply(&s, AUTOCURVE_NIGHT, 0xFE));
  assert(autocurve_policy_apply(&s, AUTOCURVE_NIGHT, AUTOCURVE_POLICY_NULL));
  assert(s.sou_night == AUTOCURVE_POLICY_NULL);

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
