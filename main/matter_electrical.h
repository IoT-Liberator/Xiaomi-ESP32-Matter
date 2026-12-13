#pragma once
#include "purifier_model.h"
#include <esp_matter.h>
bool matter_electrical_init(esp_matter::node_t *node);
uint64_t matter_electrical_update(const purifier_estimate_t &estimate, uint64_t now);
void matter_electrical_invalidate();
