#pragma once

// Public Matter addresses, independent of model, sensor options and boot mode.
// See docs/MATTER_ENDPOINTS.md.
enum {
  PURIFIER_EP_ROOT = 0,
  PURIFIER_EP_CONTROL = 1,
  PURIFIER_EP_AIR = 2,
  PURIFIER_EP_ELECTRICAL = 3
};
