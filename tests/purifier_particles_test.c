/* PM1 and PM10 follow what the particle sensor supplies (main/purifier_particles.c). */
#include "purifier_particles.h"
#include <assert.h>
#include <nvs.h>
#include <stdio.h>
#include <string.h>

static int value = -1; /* -1: no such key */
static bool broken;
static unsigned writes;
esp_err_t nvs_open(const char *space, int mode, nvs_handle_t *handle) {
  assert(!strcmp(space, "purifier"));
  *handle = mode;
  return broken ? -1 : ESP_OK;
}
esp_err_t nvs_get_u8(nvs_handle_t handle, const char *key, uint8_t *out) {
  (void)handle;
  assert(!strcmp(key, "particles"));
  if (value < 0)
    return -1;
  *out = (uint8_t)value;
  return ESP_OK;
}
esp_err_t nvs_set_u8(nvs_handle_t handle, const char *key, uint8_t in) {
  assert(handle == NVS_READWRITE && !strcmp(key, "particles"));
  value = in;
  ++writes;
  return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t handle) { return handle == NVS_READWRITE ? ESP_OK : -1; }
void nvs_close(nvs_handle_t handle) { (void)handle; }

static const particles_seen_t nothing = {0}, h43 = {.pm25_only = true},
                              both = {.pm1 = true, .pm10 = true}, pm1 = {.pm1 = true},
                              pm10 = {.pm10 = true};
static unsigned now;
/* True when a restart was asked within `seconds`. */
static bool run(const particles_seen_t *seen, bool quiet, unsigned seconds) {
  for (unsigned i = 0; i < seconds; ++i)
    if (purifier_particles_changed(seen, quiet, ++now))
      return true;
  return false;
}

int main(void) {
  /* The 3H with an H43 sensor: neither, from the first start on, and never a restart. */
  assert(purifier_particles_load() == 0);
  assert(!run(&nothing, true, 300) && !run(&h43, true, 3000) && !writes);

  /* A sensor that supplies them: one restart, then no more. */
  assert(!run(&both, true, 59));
  assert(run(&both, true, 5) && value == 3 && writes == 1);
  assert(purifier_particles_changed(&both, true, ++now)); /* until it happens */
  assert(!purifier_particles_changed(&both, false, ++now) && writes == 1);
  assert(purifier_particles_load() == 3);
  assert(!run(&both, true, 3000) && !run(&nothing, true, 3000) && writes == 1);
  /* One of the two missing does not take it away. */
  assert(!run(&pm1, true, 3000) && !run(&both, true, 3000) && writes == 1);

  /* Exchanged for an H43. */
  assert(run(&h43, true, 100) && value == 0 && purifier_particles_load() == 0);

  /* The two readings come one after the other, and one missed moment starts the time again. */
  writes = 0;
  assert(!run(&pm10, true, 20) && !run(&both, true, 30) && !run(&nothing, true, 1));
  assert(!run(&both, true, 59) && run(&both, true, 3) && value == 3 && writes == 1);

  /* Not during a pairing, nor right after it. */
  value = -1;
  assert(purifier_particles_load() == 0);
  assert(!run(&both, false, 3000) && !run(&both, true, 59) && run(&both, true, 3));

  /* A damaged value is none. Without storage nothing is known, and there is no restart. */
  value = 77;
  assert(purifier_particles_load() == 0);
  broken = true;
  writes = 0;
  assert(purifier_particles_load() == 0 && !run(&both, true, 3000) && !writes);
  puts("purifier_particles_test: ok");
}
