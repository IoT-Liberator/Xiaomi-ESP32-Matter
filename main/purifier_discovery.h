#pragma once

// CHIP's DNS-SD advertiser builds in a separate GN target. It checks the array
// size and copies the name at runtime, after matter_runtime_start fills it.
extern char purifier_discovery_name[sizeof("Mi Air Purifier 3H-0000")];
#define CHIP_DEVICE_CONFIG_ENABLE_COMMISSIONABLE_DEVICE_NAME 1
#define CHIP_DEVICE_CONFIG_DEVICE_NAME purifier_discovery_name
