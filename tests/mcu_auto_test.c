/* The controller firmware an application belongs with, brought by itself (main/mcu_auto.c). */
#include "mcu_auto.h"
#include "stm32_update.h"
#include <assert.h>
#include <nvs.h>
#include <stdio.h>
#include <string.h>

/* The store, the job and NVS as this module sees them. The version wanted is 1.2.3. */
static uint32_t record, in_store; /* major, minor, patch as one number, 0: nothing that verifies */
static bool nvs_broken;
static unsigned fetches, installs;
static const char *state;
static stm32_update_result_t last;

esp_err_t nvs_open(const char *space, int mode, nvs_handle_t *handle) {
  assert(!strcmp(space, "purifier"));
  *handle = mode;
  return nvs_broken ? -1 : ESP_OK;
}
esp_err_t nvs_get_u32(nvs_handle_t handle, const char *key, uint32_t *value) {
  (void)handle;
  assert(!strcmp(key, "mcu_auto"));
  *value = record;
  return record ? ESP_OK : -1;
}
esp_err_t nvs_set_u32(nvs_handle_t handle, const char *key, uint32_t value) {
  assert(handle == NVS_READWRITE && !strcmp(key, "mcu_auto"));
  record = value;
  return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t handle) { return handle == NVS_READWRITE ? ESP_OK : -1; }
void nvs_close(nvs_handle_t handle) { (void)handle; }
bool stm32_update_store_verify(stm32_update_kind_t kind, uint32_t *length, uint8_t digest[32]) {
  assert(kind == STM32_UPDATE_APP && !length && !digest);
  return in_store != 0;
}
bool stm32_update_store_read(stm32_update_kind_t kind, uint32_t at, uint8_t *data, size_t size) {
  (void)data;
  assert(kind == STM32_UPDATE_APP && !at &&
         size == STM32_UPDATE_SIGNED_OFFSET + STM32_UPDATE_SIGNED_BYTES);
  return true;
}
bool stm32_update_image_signed(const uint8_t *head, stm32_update_signed_t *out) {
  (void)head;
  *out = (stm32_update_signed_t){.major = (uint16_t)(in_store / 1000000),
                                 .minor = (uint16_t)(in_store / 1000 % 1000),
                                 .patch = (uint16_t)(in_store % 1000)};
  return true;
}
const char *stm32_update_state(void) { return state; }
stm32_update_result_t stm32_update_last_result(void) { return last; }
bool stm32_update_start_release(void) {
  ++fetches;
  state = "downloading";
  return true;
}
bool stm32_update_start(const char *url, const char *digest, stm32_update_kind_t kind, bool install,
                        bool replace, bool without_backup) {
  assert(!url && !digest && kind == STM32_UPDATE_APP && install && !replace && without_backup);
  ++installs;
  state = "installing";
  return true;
}

static unsigned now;
static void run(const char *version, bool original, bool quiet, unsigned seconds) {
  const mcu_auto_seen_t seen = {.original = original, .version = version};
  while (seconds--)
    mcu_auto_tick(&seen, quiet, ++now);
}
static void ends(stm32_update_result_t result, uint32_t stored) {
  last = result;
  state = result == STM32_UPDATE_DONE ? NULL : "failed";
  if (stored)
    in_store = stored;
}
static void fresh(void) {
  record = in_store = fetches = installs = 0;
  state = NULL;
  last = STM32_UPDATE_DONE;
  now += 100000;
  run("1.2.3+1", false, true, 1);
}

int main(void) {
  /* The right one, a newer one, and one that has not said anything yet. */
  run("1.2.3+00000001", false, true, 5000);
  run("1.3.0+00000001", false, true, 5000);
  run("", false, true, 5000);
  assert(!fetches && !installs && !record);

  /* An older one: after a minute the file, after another the transfer, counted first. */
  fresh();
  run("1.2.2+1", false, true, 60);
  assert(!fetches);
  run("1.2.2+1", false, true, 2);
  assert(fetches == 1);
  run("1.2.2+1", false, true, 500);
  assert(fetches == 1 && !installs && !record);
  ends(STM32_UPDATE_DONE, 1002003);
  run("1.2.2+1", false, true, 70);
  assert(fetches == 1 && installs == 1 && record == 1002003 * 4 + 1);
  ends(STM32_UPDATE_DONE, 0);
  run("1.2.3+1", false, true, 100000);
  assert(fetches == 1 && installs == 1);

  /* The original one is replaced too. What is stored already is not fetched. */
  fresh();
  in_store = 1002003;
  run("", true, true, 70);
  assert(!fetches && installs == 1);

  /* It does not take it: three times, half an hour apart, and no more after a restart either. */
  for (unsigned i = 0; i < 3; ++i) {
    ends(STM32_UPDATE_E_NOT_STARTED, 0);
    run("", true, true, 1500);
    assert(installs == i + 1);
    run("", true, true, 500);
    assert(installs == (i < 2 ? i + 2 : 3));
  }
  now += 100000;
  run("", true, true, 100000);
  assert(installs == 3 && record == 1002003 * 4 + 3);

  /* No file: again after half an hour. A stored one of another version does not count. */
  fresh();
  in_store = 1002002;
  run("1.2.2+1", false, true, 70);
  assert(fetches == 1);
  ends(STM32_UPDATE_E_DOWNLOAD, 0);
  run("1.2.2+1", false, true, 1700);
  assert(fetches == 1);
  run("1.2.2+1", false, true, 300);
  assert(fetches == 2 && !installs && !record);
  /* From then on once a day. A model without a published file is no fault: the job ends idle, and
   * the original controller stays. */
  for (unsigned day = 0; day < 3; ++day) {
    last = STM32_UPDATE_E_DOWNLOAD;
    state = NULL;
    run("1.2.2+1", false, true, 86000);
    assert(fetches == day + 2);
    run("1.2.2+1", false, true, 600);
    assert(fetches == day + 3 && !installs && !record);
  }

  /* Not during a pairing, without a network or on trial, and the minute starts over after it. */
  fresh();
  run("1.2.2+1", false, false, 5000);
  run("1.2.2+1", false, true, 50);
  run("1.2.2+1", false, false, 1);
  run("1.2.2+1", false, true, 50);
  assert(!fetches);

  /* What the owner installed stays: until an application wants another version. */
  fresh();
  mcu_auto_keep();
  in_store = 1002003;
  run("1.2.2+1", false, true, 5000);
  run("", true, true, 5000);
  assert(!fetches && !installs);
  record = 1002002 * 4 + 3;
  run("", true, true, 5000);
  assert(installs == 1);

  /* Without storage the tries cannot be counted, so there is none. */
  fresh();
  in_store = 1002003;
  nvs_broken = true;
  run("", true, true, 5000);
  assert(!installs);
  puts("mcu_auto_test: ok");
}
