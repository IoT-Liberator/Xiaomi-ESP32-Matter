#pragma once
#include "purifier_settings.h"
#include <esp_matter.h>
bool matter_vendor_init(esp_matter::endpoint_t *ep, const purifier_settings::State &settings);
