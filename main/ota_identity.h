#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
  uint32_t previous, target;
  char project[32], version[32];
} ota_identity_t;
/* Fixed-size descriptor fields must be terminated before comparing or parsing. */
bool ota_identity_matches(const ota_identity_t *identity, const char project[32],
                          const char version[32]);
#include <esp_partition.h>
/* The project name an update has to carry, given the one it does carry: the running one, or for a
 * purifier the one of the image for all five, which takes the place of the images for one model. */
const char *ota_identity_project(const char incoming[32]);
/* Called only after signature verification, before boot partition selection. */
bool ota_identity_prepare(const esp_partition_t *partition, uint32_t target, uint32_t current);
bool ota_identity_candidate_valid(void);
#ifdef __cplusplus
}
#endif
