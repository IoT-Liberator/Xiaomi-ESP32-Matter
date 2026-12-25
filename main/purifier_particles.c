#include "purifier_particles.h"
#include <esp_log.h>
#include <nvs.h>

#define SPACE "purifier" /* also main/purifier_settings.cpp and main/purifier_select.c */
#define KEY "particles"
/* Both readings of one sensor come within this time. And a pairing that has just ended is left
 * alone for as long. */
#define SETTLE_S 60u

static uint8_t registered, found;
static bool counting, stored;
static unsigned since;

uint8_t purifier_particles_load(void) {
  nvs_handle_t handle;
  registered = found = 0;
  counting = stored = false;
  if (nvs_open(SPACE, NVS_READONLY, &handle) == ESP_OK) {
    if (nvs_get_u8(handle, KEY, &registered) != ESP_OK ||
        registered > (PARTICLES_PM1 | PARTICLES_PM10))
      registered = 0;
    nvs_close(handle);
  }
  return registered;
}

static bool store(uint8_t value) {
  nvs_handle_t handle;
  if (nvs_open(SPACE, NVS_READWRITE, &handle) != ESP_OK)
    return false;
  bool ok = nvs_set_u8(handle, KEY, value) == ESP_OK && nvs_commit(handle) == ESP_OK;
  nvs_close(handle);
  return ok;
}

bool purifier_particles_changed(const particles_seen_t *seen, bool quiet, unsigned seconds) {
  if (stored)
    return quiet;
  if (seen->pm25_only)
    found = 0;
  else if (seen->pm1 || seen->pm10)
    /* One of them missing for a while does not take it away. Only an H43 does. */
    found |= registered | (seen->pm1 ? PARTICLES_PM1 : 0) | (seen->pm10 ? PARTICLES_PM10 : 0);
  else
    found = 0; /* no reading says nothing: the fan may be off */
  bool known = seen->pm25_only || found;
  if (!known || !quiet || found == registered) {
    counting = false;
    return false;
  }
  if (!counting) {
    counting = true;
    since = seconds;
  }
  if (seconds - since < SETTLE_S)
    return false;
  /* Without storage there is no restart, or the unit would restart for ever. */
  if (!store(found)) {
    counting = false;
    return false;
  }
  ESP_LOGE("particles", "PM1 and PM10 of the sensor: %u, registered %u: restarting", found,
           registered);
  stored = true;
  return true;
}
