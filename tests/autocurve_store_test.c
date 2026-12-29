#include "autocurve_store.h"
#include "nvs.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static autocurve_state_t edited(unsigned n) {
  autocurve_state_t s;
  autocurve_defaults(&s);
  s.home = (uint8_t)(n % 4);
  s.night = (uint8_t)(n % 3);
  s.f_night = n & 1;
  s.t_night = 1000 + n;
  s.ctx[n % 4] = 0xFF008528u;
  s.sou_away = (uint8_t)(n % 3);
  autocurve_revise(&s, true);
  return s;
}

static bool same(const autocurve_state_t *a, const autocurve_state_t *b) {
  uint8_t x[AUTOCURVE_RECORD_BYTES], y[AUTOCURVE_RECORD_BYTES];
  autocurve_record_t ra = {1, *a}, rb = {1, *b};
  return autocurve_encode(&ra, x, sizeof(x)) && autocurve_encode(&rb, y, sizeof(y)) &&
         !memcmp(x, y, sizeof(x));
}

static void reboot(autocurve_store_t *store, autocurve_state_t *state) {
  fake_nvs_power_on();
  assert(autocurve_store_load(store, state));
}

int main(void) {
  autocurve_store_t store;
  autocurve_state_t state, defaults;
  autocurve_defaults(&defaults);

  /* First boot: no namespace, the defaults, nothing written. */
  fake_nvs_reset();
  assert(autocurve_store_load(&store, &state) && same(&state, &defaults));
  assert(fake_nvs_writes() == 0);

  /* Every field survives a restart, and writes alternate between the two records. */
  autocurve_state_t one = edited(1), two = edited(2), three = edited(3);
  assert(autocurve_store_commit(&store, &one) == AUTOCURVE_STORE_OK);
  assert(fake_nvs_find("nvs", "autocurve", "bin_a") && !fake_nvs_find("nvs", "autocurve", "bin_b"));
  reboot(&store, &state);
  assert(same(&state, &one));
  assert(autocurve_store_commit(&store, &two) == AUTOCURVE_STORE_OK);
  assert(fake_nvs_find("nvs", "autocurve", "bin_b"));
  reboot(&store, &state);
  assert(same(&state, &two) && store.record[1].gen == 2);
  assert(fake_nvs_find("nvs", "autocurve", "bin_a")->size == AUTOCURVE_RECORD_BYTES);

  /* A power cut before the write: the old state, whole; the next write goes to the same record. */
  fake_nvs_cut_after(0);
  assert(autocurve_store_commit(&store, &three) == AUTOCURVE_STORE_FAULT);
  assert(store.degraded);
  reboot(&store, &state);
  assert(same(&state, &two) && !store.degraded);
  assert(autocurve_store_commit(&store, &three) == AUTOCURVE_STORE_OK);
  reboot(&store, &state);
  assert(same(&state, &three) && store.record[0].gen == 3);

  /* A record damaged in flash: the other one. */
  fake_nvs_corrupt_write(0);
  assert(autocurve_store_commit(&store, &one) == AUTOCURVE_STORE_OK);
  reboot(&store, &state);
  assert(same(&state, &three) && !store.valid[1] && store.valid[0]);
  /* And the next write replaces the damaged one. */
  assert(autocurve_store_commit(&store, &two) == AUTOCURVE_STORE_OK);
  reboot(&store, &state);
  assert(same(&state, &two) && store.valid[0] && store.valid[1]);

  /* Generation wrap: {0xFFFFFFFF, 1} reads as 1 being newer. */
  fake_nvs_reset();
  memset(&store, 0, sizeof(store));
  store.valid[1] = true;
  store.record[1].gen = 0xFFFFFFFEu;
  store.record[1].state = one;
  assert(autocurve_store_commit(&store, &two) == AUTOCURVE_STORE_OK);   /* a: 0xFFFFFFFF */
  assert(autocurve_store_commit(&store, &three) == AUTOCURVE_STORE_OK); /* b: 0 */
  assert(autocurve_store_commit(&store, &one) == AUTOCURVE_STORE_OK);   /* a: 1 */
  reboot(&store, &state);
  assert(same(&state, &one) && store.record[0].gen == 1 && store.record[1].gen == 0);

  /* No space: refused, nothing changed, not degraded. */
  fake_nvs_fail_writes(ESP_ERR_NVS_NOT_ENOUGH_SPACE);
  assert(autocurve_store_commit(&store, &two) == AUTOCURVE_STORE_NO_SPACE);
  assert(!store.degraded);
  fake_nvs_fail_writes(ESP_OK);
  reboot(&store, &state);
  assert(same(&state, &one));

  /* Any other error: degraded until the next boot, later writes refused without trying. */
  fake_nvs_fail_writes(ESP_FAIL);
  assert(autocurve_store_commit(&store, &two) == AUTOCURVE_STORE_FAULT && store.degraded);
  fake_nvs_fail_writes(ESP_OK);
  unsigned writes = fake_nvs_writes();
  assert(autocurve_store_commit(&store, &two) == AUTOCURVE_STORE_DEGRADED);
  assert(autocurve_store_reset(&store) == AUTOCURVE_STORE_DEGRADED);
  assert(fake_nvs_writes() == writes);
  reboot(&store, &state);
  assert(same(&state, &one) && !store.degraded);

  /* A read error other than "absent": no defaults, the caller starts in safe mode. */
  fake_nvs_fail_reads(true);
  assert(!autocurve_store_load(&store, &state));
  /* Factory reset still works there, and the first boot after it has the defaults. */
  fake_nvs_fail_reads(false);
  assert(autocurve_store_reset(&store) == AUTOCURVE_STORE_OK);
  reboot(&store, &state);
  assert(same(&state, &defaults));
  /* Reset without space: refused. */
  assert(autocurve_store_commit(&store, &three) == AUTOCURVE_STORE_OK);
  fake_nvs_fail_writes(ESP_ERR_NVS_NOT_ENOUGH_SPACE);
  assert(autocurve_store_reset(&store) == AUTOCURVE_STORE_NO_SPACE);
  fake_nvs_fail_writes(ESP_OK);
  reboot(&store, &state);
  assert(same(&state, &three));

  /* A record that is not one (wrong type, too long, garbage): as absent. */
  fake_nvs_reset();
  nvs_handle_t h;
  assert(nvs_open_from_partition("nvs", "autocurve", NVS_READWRITE, &h) == ESP_OK);
  assert(nvs_set_u32(h, "bin_a", 5) == ESP_OK);
  uint8_t oversized[AUTOCURVE_RECORD_BYTES + 1] = {0};
  assert(nvs_set_blob(h, "bin_b", oversized, sizeof(oversized)) == ESP_OK);
  nvs_close(h);
  assert(autocurve_store_load(&store, &state) && same(&state, &defaults));
  assert(!store.valid[0] && !store.valid[1]);

  /* A unit with text records starts with defaults and can save binary profiles. */
  fake_nvs_reset();
  assert(nvs_open_from_partition("nvs", "autocurve", NVS_READWRITE, &h) == ESP_OK);
  assert(nvs_set_str(h, "state_a", "text") == ESP_OK);
  assert(nvs_set_str(h, "state_b", "text") == ESP_OK);
  nvs_close(h);
  reboot(&store, &state);
  assert(same(&state, &defaults));
  assert(autocurve_store_commit(&store, &one) == AUTOCURVE_STORE_OK);
  assert(autocurve_store_commit(&store, &two) == AUTOCURVE_STORE_OK);
  reboot(&store, &state);
  assert(same(&state, &two) && store.valid[0] && store.valid[1]);

  /* The one-time key su_skip: absent, nothing written. */
  fake_nvs_reset();
  char skip[AUTOCURVE_SKIP_MAX];
  assert(autocurve_store_skip_take(skip) && skip[0] == 0 && fake_nvs_writes() == 0);
  assert(autocurve_store_load(&store, &state));
  /* Written by an OTA, read and consumed at the next boot. */
  assert(autocurve_store_skip_write(&store, "1.2.3"));
  assert(fake_nvs_find("nvs", "autocurve", "su_skip"));
  assert(autocurve_store_skip_take(skip) && !strcmp(skip, "1.2.3"));
  assert(!fake_nvs_find("nvs", "autocurve", "su_skip"));
  assert(autocurve_store_skip_take(skip) && skip[0] == 0);
  /* The namespace exists without the key. */
  assert(autocurve_store_commit(&store, &defaults) == AUTOCURVE_STORE_OK);
  assert(autocurve_store_skip_take(skip) && skip[0] == 0);
  /* Refused: empty, too long, a degraded store, a failing write. */
  assert(!autocurve_store_skip_write(&store, "") && !autocurve_store_skip_write(&store, NULL));
  char too_long[AUTOCURVE_SKIP_MAX + 1];
  memset(too_long, '9', AUTOCURVE_SKIP_MAX);
  too_long[AUTOCURVE_SKIP_MAX] = 0;
  assert(!autocurve_store_skip_write(&store, too_long));
  fake_nvs_fail_writes(ESP_FAIL);
  assert(!autocurve_store_skip_write(&store, "1.2.4"));
  fake_nvs_fail_writes(ESP_OK);
  store.degraded = true;
  assert(!autocurve_store_skip_write(&store, "1.2.4"));
  assert(!fake_nvs_find("nvs", "autocurve", "su_skip"));
  /* A key of the wrong type is consumed and reads as absent; an unreadable store too. */
  assert(nvs_open_from_partition("nvs", "autocurve", NVS_READWRITE, &h) == ESP_OK);
  assert(nvs_set_u32(h, "su_skip", 7) == ESP_OK);
  nvs_close(h);
  assert(!autocurve_store_skip_take(skip) && skip[0] == 0);
  assert(!fake_nvs_find("nvs", "autocurve", "su_skip"));
  fake_nvs_fail_reads(true);
  assert(!autocurve_store_skip_take(skip) && skip[0] == 0);
  fake_nvs_fail_reads(false);
  /* A cut before the erase: read all the same; the key stays for the next boot. */
  store.degraded = false;
  assert(autocurve_store_skip_write(&store, "1.2.5"));
  fake_nvs_cut_after(0);
  assert(autocurve_store_skip_take(skip) && !strcmp(skip, "1.2.5"));
  fake_nvs_power_on();
  assert(fake_nvs_find("nvs", "autocurve", "su_skip"));

  puts("autocurve_store_test: ok");
  return 0;
}
