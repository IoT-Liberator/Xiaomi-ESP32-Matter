#pragma once
#include <esp_matter.h>
bool matter_binding_init(esp_matter::endpoint_t *endpoint);
void matter_binding_poll();
bool matter_binding_pm(float *value);
