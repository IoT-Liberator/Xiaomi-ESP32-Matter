#pragma once
#include <stdbool.h>
/* Which purifier this is, in the image for all five (docs/UNIFIED_IMAGE.md). */
/* Before the MCU link and Matter: the model stored by an earlier start, otherwise the one in the
 * original firmware's settings. Leaves PURIFIER_ID_UNKNOWN when neither knows. */
void purifier_select(void);
/* The controller named another model than the one in use: stores it and restarts. Returns when
 * there is nothing to correct, or it could not be stored. */
void purifier_select_correct(void);
