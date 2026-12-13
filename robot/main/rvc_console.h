#pragma once
#include "esp_log.h"

// J1 receives only explicitly selected robot diagnostics. Use IDF's colors,
// timestamp, tag and line ending, but keep the SDK vprintf sink muted.
// One ROM write per line, independent of the signed image's SDK log level.
#define RVC_LOG(level, format, ...)                                                                \
  esp_rom_printf(LOG_FORMAT(level, format), esp_log_timestamp(), "rvc", ##__VA_ARGS__)
