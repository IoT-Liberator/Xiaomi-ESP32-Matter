#pragma once
#include <stdbool.h>
#include <string.h>
/* An image of this project, by the project name in its descriptor: the running one or, on a
 * purifier, any of the purifier images. The one for all five took the place of those for one model.
 */
static inline bool image_family(const char project[32], const char *running) {
#if !(defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1)
  if (!strncmp(project, "airpurifier_", 12))
    return true;
#endif
  return !strncmp(project, running, 32);
}
