#pragma once

// Host double for the ESP-IDF V1 formatter with colors enabled.
#define LOG_COLOR_D ""
#define LOG_COLOR_I "\033[0;32m"
#define LOG_COLOR_W "\033[0;33m"
#define LOG_COLOR_E "\033[0;31m"
#define LOG_FORMAT(level, fmt) LOG_COLOR_##level #level " (%u) %s: " fmt "\033[0m\n"
static inline unsigned esp_log_timestamp(void) { return 1234; }
int esp_rom_printf(const char *format, ...) __attribute__((format(printf, 1, 2)));
