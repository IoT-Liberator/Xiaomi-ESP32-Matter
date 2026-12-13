#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Signed ESP32 updates only. The optional profile excludes the J1 station setup.
void rvc_ota_begin(void);
void rvc_ota_storage_ready(void);
void rvc_ota_fail(void);
void rvc_ota_tick(unsigned elapsed_seconds);
bool rvc_ota_busy(void);
// Explicit owner request to restore the known, signed MJSTG1 stock application.
bool rvc_restore_stock(const char *url, const char *md5);

// Register before esp_matter::start, then forward validation and apply events on the CHIP task.
bool rvc_ota_configure(void);
void rvc_ota_image_checked(bool valid);
void rvc_ota_apply_failed(void);

#ifdef __cplusplus
}
#endif
