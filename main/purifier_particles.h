#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* PM1 and PM10 in Matter exist only where the particle sensor supplies them
 * (docs/MATTER_FEATURES.md). The node is built before the controller has answered, so the answer of
 * an earlier start decides. */
enum { PARTICLES_PM1 = 1, PARTICLES_PM10 = 2 };

/* What this start registers, read once from NVS. Neither when nothing is known. */
uint8_t purifier_particles_load(void);

/* What the controller tells now. */
typedef struct {
  bool pm1, pm10; /* a reading came */
  bool pm25_only; /* an H43 sensor, by its kind or its serial number: it measures neither */
} particles_seen_t;

/* Called about every second with the seconds since the start. `quiet`: no pairing, no trial image.
 * True when a restart is due: what was seen differs from what is registered and has been stored.
 * Asked again until the restart happens. */
bool purifier_particles_changed(const particles_seen_t *seen, bool quiet, unsigned seconds);
#ifdef __cplusplus
}
#endif
