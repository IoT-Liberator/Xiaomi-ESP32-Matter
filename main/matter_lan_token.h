#pragma once

#include <esp_matter.h>

namespace matter_lan_token {
inline constexpr uint16_t Endpoint = 1;
inline constexpr uint32_t Cluster = 0xFFF2FC00;
inline constexpr uint32_t GetOrProvisionLanToken = 8;
inline constexpr uint32_t LanTokenResponse = 9;
} // namespace matter_lan_token

// Called on the Matter task during data-model creation.
bool matter_lan_token_init(esp_matter::endpoint_t *endpoint);
