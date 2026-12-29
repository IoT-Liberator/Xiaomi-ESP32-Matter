#pragma once
#include <esp_matter.h>
bool matter_binding_init(esp_matter::endpoint_t *endpoint);
void matter_binding_poll();
bool matter_binding_slot(chip::FabricIndex fabric, chip::NodeId node, chip::EndpointId endpoint,
                         uint8_t *slot);
