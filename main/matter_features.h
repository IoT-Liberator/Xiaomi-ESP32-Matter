#pragma once
#include "purifier_model.h"
#include <esp_matter.h>
/* All APIs in this header run on the CHIP task, except init before stack startup. */
bool matter_features_init(esp_matter::node_t *node);
void matter_features_update(const purifier_snapshot_t &snapshot);
esp_err_t matter_features_attribute(uint32_t id, esp_matter_attr_val_t *value);
void matter_features_manual();
bool matter_features_select_mode(uint8_t mode);
bool matter_features_external_enabled();
purifier_estimate_t matter_features_estimate(const purifier_snapshot_t &snapshot);
bool matter_features_step(uint8_t direction, bool wrap, bool lowest_off);
bool matter_features_reset_preferences();
extern "C" {
/* For SNTP's last resort (docs/SERVICE_LIFECYCLE.md, "Time"): a schedule or context rule is
 * enabled; a time zone is known. As of the last snapshot. Any task. */
bool matter_features_time_rules(void);
bool matter_features_time_zone(void);
}
