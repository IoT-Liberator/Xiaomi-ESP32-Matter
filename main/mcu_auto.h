#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* The controller firmware this application belongs with (mcu-release.txt), brought by itself
 * (docs/MCU_UPDATE.md, "By itself"). */
typedef struct {
  bool original;       /* a controller without service 91 answers */
  const char *version; /* 91:5 of this project's controller, "" while unknown */
} mcu_auto_seen_t;
/* About every second, with the seconds since the start. `quiet`: a network, no pairing, no trial
 * image, no update of the application. */
void mcu_auto_tick(const mcu_auto_seen_t *seen, bool quiet, unsigned seconds);
/* The owner installs a controller image of their choice: it stays, until an application that
 * belongs with another version. */
void mcu_auto_keep(void);
#ifdef __cplusplus
}
#endif
