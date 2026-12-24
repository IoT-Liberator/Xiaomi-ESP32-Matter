/* The unified image (PURIFIER_UNIFIED) told which model it runs on, before main(). */
#include "purifier_profile.h"
__attribute__((constructor)) static void choose(void) { purifier_id = TEST_ID; }
