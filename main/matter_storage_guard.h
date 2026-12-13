#pragma once
/* Reads the statistics of Matter's NVS partition and applies the rule of main/matter_store_rule.h
 * to the three decisions taken outside a single write: whether one more fabric may be added
 * (AddNOC, and before that the commissioning window), whether the credentials of a fabric may
 * be replaced (UpdateNOC), and whether a commit may start (CommissioningComplete).
 * connectedhomeip does not survive a commit that runs out of space: an UpdateNOC whose commit
 * fails deletes the fabric it was updating. docs/STORAGE_MAP.md, "The Matter store never runs
 * out of space". */
#include "matter_store_rule.h"

#ifdef __cplusplus
extern "C" {
#endif

/* False when the statistics cannot be read: no evidence of room. */
bool matter_storage_read(matter_store_state_t *state, size_t *available);

/* Fabrics in the fabric table, a pending one included. Until it is first told, the rule assumes
 * the largest number, which reserves the most; matter_storage_prepare_start() tells it the number
 * found on flash. Callable from any task. */
void matter_storage_set_fabrics(unsigned fabrics);

/* Before the Matter stack starts, with the partition initialised. A store that honours the rule
 * is never found below its reserve; one filled by a build without the gate may be. Then the gate
 * refuses whatever would grow until room exists, and what cannot be refused may not find room:
 * the stack writes counters at every start and does not come up when that fails. So when even
 * the floor is missing, the stored subscriptions are removed here, the one family that is large,
 * that the stack starts without and that controllers set up again by themselves. */
typedef enum {
  MATTER_STORAGE_HEALTHY,       /* the reserve is there */
  MATTER_STORAGE_BELOW_RESERVE, /* growth is refused until room exists; nothing was removed */
  MATTER_STORAGE_SHED,          /* below the floor: stored subscriptions were removed */
  MATTER_STORAGE_UNREADABLE     /* no statistics */
} matter_storage_start_t;
matter_storage_start_t matter_storage_prepare_start(void);

bool matter_storage_room_for_fabric(void);
/* `acl_entries`: NVS entries the access-control entries of all fabrics occupy now. */
bool matter_storage_room_for_update(unsigned acl_entries);
bool matter_storage_room_for_commit(void);

#ifdef __cplusplus
}
#endif
