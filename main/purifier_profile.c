/* The five purifiers, for the image that chooses at the start. */
#include "purifier_wire.h"
#include <stdatomic.h>
#include <string.h>

#if PURIFIER_UNIFIED
uint8_t purifier_id;
const purifier_product_t purifier_products[PURIFIER_IDS] = {
    [PURIFIER_ID_UNKNOWN] = {"", "", "", 0, 0}, [PURIFIER_ID_MB3] = PURIFIER_PRODUCT_MB3,
    [PURIFIER_ID_MEB1] = PURIFIER_PRODUCT_MEB1, [PURIFIER_ID_MB5] = PURIFIER_PRODUCT_MB5,
    [PURIFIER_ID_VB4] = PURIFIER_PRODUCT_VB4,   [PURIFIER_ID_ZA1] = PURIFIER_PRODUCT_ZA1};
const purifier_wire_t purifier_wires[PURIFIER_IDS] = {[PURIFIER_ID_MB3] = PURIFIER_WIRE_MB3,
                                                      [PURIFIER_ID_MEB1] = PURIFIER_WIRE_MEB1,
                                                      [PURIFIER_ID_MB5] = PURIFIER_WIRE_MB5,
                                                      [PURIFIER_ID_VB4] = PURIFIER_WIRE_VB4,
                                                      [PURIFIER_ID_ZA1] = PURIFIER_WIRE_ZA1};
uint8_t purifier_id_of(const char *model) {
  for (uint8_t id = PURIFIER_ID_MB3; model && id < PURIFIER_IDS; ++id)
    if (!strcmp(model, purifier_products[id].model))
      return id;
  return PURIFIER_ID_UNKNOWN;
}
static _Atomic uint8_t announced;
void purifier_announced(uint8_t id) {
  if (id != PURIFIER_ID_UNKNOWN)
    atomic_store(&announced, id);
}
uint8_t purifier_contradicted(void) {
  uint8_t id = atomic_load(&announced);
  return id == purifier_id ? PURIFIER_ID_UNKNOWN : id;
}
#endif
