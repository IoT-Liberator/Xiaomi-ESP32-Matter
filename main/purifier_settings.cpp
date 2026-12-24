#include "purifier_settings.h"
#include <nvs.h>
namespace purifier_settings {
namespace {
State state;
nvs_handle_t storage;
} // namespace
const State &get() { return state; }
bool init() {
  if (nvs_open("purifier", NVS_READWRITE, &storage) != ESP_OK)
    return false;
  state.calibration = {PURIFIER_FULL_RPM, 38000, 0};
  purifier_calibration_t saved{};
  size_t size = sizeof(saved);
  if (nvs_get_blob(storage, "model", &saved, &size) == ESP_OK && size == sizeof(saved) &&
      purifier_calibration_valid(&saved)) {
    // Older 3H versions stored the default 3000 RPM together with any other field. Use
    // the top speed, or the fan at full speed reads 72%.
    if (!PURIFIER_COMPANION && saved.full_rpm == 3000)
      saved.full_rpm = PURIFIER_FULL_RPM;
    state.calibration = saved;
  }
  (void)nvs_get_u8(storage, "air_policy", &state.air_policy);
  if (state.air_policy > 1)
    state.air_policy = 0;
  for (unsigned i = 0; i < PURIFIER_SCHEDULE_SLOTS; ++i) {
    char key[] = "rule0";
    key[4] += i;
    uint32_t value = 0;
    (void)nvs_get_u32(storage, key, &value);
    state.rules[i] = purifier_schedule_valid(value) ? value : 0;
  }
  return true;
}
bool set_calibration(const purifier_calibration_t &value) {
  if (!purifier_calibration_valid(&value) ||
      nvs_set_blob(storage, "model", &value, sizeof(value)) != ESP_OK ||
      nvs_commit(storage) != ESP_OK)
    return false;
  state.calibration = value;
  return true;
}
bool set_rule(unsigned slot, uint32_t value) {
  if (slot >= PURIFIER_SCHEDULE_SLOTS || !purifier_schedule_valid(value))
    return false;
  char key[] = "rule0";
  key[4] += slot;
  if (nvs_set_u32(storage, key, value) != ESP_OK || nvs_commit(storage) != ESP_OK)
    return false;
  state.rules[slot] = value;
  return true;
}
bool set_air_policy(uint8_t value) {
  if (value > 1 || nvs_set_u8(storage, "air_policy", value) != ESP_OK ||
      nvs_commit(storage) != ESP_OK)
    return false;
  state.air_policy = value;
  return true;
}
bool reset_preferences() {
  for (unsigned i = 0; i < PURIFIER_SCHEDULE_SLOTS; ++i) {
    char key[] = "rule0";
    key[4] += i;
    esp_err_t err = nvs_erase_key(storage, key);
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND)
      return false;
  }
  esp_err_t err = nvs_erase_key(storage, "air_policy");
  if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND)
    return false;
  if (nvs_commit(storage) != ESP_OK)
    return false;
  for (auto &rule : state.rules)
    rule = 0;
  state.air_policy = 0;
  return true;
}
} // namespace purifier_settings
