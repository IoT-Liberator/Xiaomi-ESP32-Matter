#pragma once
#include <stdbool.h>
#ifdef __cplusplus
#include <esp_matter.h>
bool matter_lifecycle_init(esp_matter::endpoint_t *endpoint);
extern "C" {
#endif
void matter_lifecycle_service(bool matter_started);
/* At least one fabric, as of the last matter_lifecycle_refresh_fabrics(). Any task. */
bool matter_lifecycle_commissioned(void);
/* A commissioning window is open, as of the last matter_lifecycle_pairing_poll(). Any task. */
bool matter_lifecycle_window_open(void);
/* Somebody pairs now, or an owner has opened a window for another controller. The window that a
 * unit without an owner keeps open is not one. As of the last matter_lifecycle_pairing_poll(). Any
 * task. */
bool matter_lifecycle_pairing(void);
#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
uint8_t matter_lifecycle_result();
// Tells the storage rule how many fabrics exist. Matter task only.
void matter_lifecycle_refresh_fabrics();
// The pairing code on the MCU's panel follows the commissioning window: shown while it is open,
// hidden when it closes, whoever opened it. Matter task only; called on every runtime poll.
void matter_lifecycle_pairing_poll();
#endif
