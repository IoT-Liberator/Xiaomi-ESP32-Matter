#include "mcu_auto.h"
#include "stm32_update.h"
#include "xiaomi_policy.h"
#include <esp_log.h>
#include <nvs.h>
#include <string.h>

#define KEY "mcu_auto" /* the version wanted * 4 + how often it was offered; 3: no more */
#define TRIES 3u
#define SETTLE_S 60u /* the controller has said the same for this long */
#define AGAIN_S 1800u
#define DAY_S 86400u

static unsigned since, next;
static bool counting, loading, missed;

static uint32_t wanted(void) {
  uint32_t number = 0;
  return xiaomi_version_number(MCU_RELEASE, &number) ? number : 0;
}
static uint32_t installed(const char *version) {
  char text[12] = "";
  uint32_t number;
  size_t length = strcspn(version, "+");
  if (length < sizeof text)
    memcpy(text, version, length);
  return xiaomi_version_number(text, &number) ? number : 0;
}
static uint32_t stored(void) {
  uint8_t head[STM32_UPDATE_SIGNED_OFFSET + STM32_UPDATE_SIGNED_BYTES];
  stm32_update_signed_t fields;
  if (!stm32_update_store_verify(STM32_UPDATE_APP, NULL, NULL) ||
      !stm32_update_store_read(STM32_UPDATE_APP, 0, head, sizeof head) ||
      !stm32_update_image_signed(head, &fields))
    return 0;
  return fields.major * 1000000u + fields.minor * 1000u + fields.patch;
}
static uint32_t tries(void) {
  nvs_handle_t handle;
  uint32_t record = 0;
  if (nvs_open("purifier", NVS_READONLY, &handle) == ESP_OK) {
    if (nvs_get_u32(handle, KEY, &record) != ESP_OK)
      record = 0;
    nvs_close(handle);
  }
  return record / 4 == wanted() ? record % 4 : 0;
}
static bool set_tries(uint32_t count) {
  nvs_handle_t handle;
  if (nvs_open("purifier", NVS_READWRITE, &handle) != ESP_OK)
    return false;
  bool ok =
      nvs_set_u32(handle, KEY, wanted() * 4 + count) == ESP_OK && nvs_commit(handle) == ESP_OK;
  nvs_close(handle);
  return ok;
}

void mcu_auto_keep(void) { (void)set_tries(TRIES); }

void mcu_auto_tick(const mcu_auto_seen_t *seen, bool quiet, unsigned seconds) {
  const char *state = stm32_update_state();
  const uint32_t has = installed(seen->version);
  if (!quiet || (state && strcmp(state, "failed")) || (seen->original ? has : !has) ||
      has >= wanted()) {
    counting = false;
    return;
  }
  if (!counting) {
    counting = true;
    since = seconds;
  }
  if (loading) {
    loading = false;
    /* No network, no such file, or one that is not for this purifier. The controller stays as it
     * is. Once more soon, then once a day: a model may have no published file at all. */
    if (stm32_update_last_result() != STM32_UPDATE_DONE) {
      next = seconds + (missed ? DAY_S : AGAIN_S);
      missed = true;
    }
  }
  if (seconds - since < SETTLE_S || seconds < next)
    return;
  next = seconds + AGAIN_S;
  const uint32_t count = tries();
  if (count >= TRIES)
    return;
  if (stored() != wanted()) {
    loading = stm32_update_start_release();
    if (loading)
      next = 0;
  } else if (set_tries(count + 1)) { /* counted first: a restart in the middle counts too */
    ESP_LOGE("mcu_auto", "Installing controller firmware %s, try %u", MCU_RELEASE,
             (unsigned)count + 1);
    (void)stm32_update_start(NULL, NULL, STM32_UPDATE_APP, true, false, true);
  }
}
