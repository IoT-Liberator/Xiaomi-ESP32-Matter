#include "autocurve_safe.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const uint8_t image_a[AUTOCURVE_SAFE_ID_BYTES] = {1, 2, 3, 4, 5, 6, 7, 8};
static const uint8_t image_b[AUTOCURVE_SAFE_ID_BYTES] = {1, 2, 3, 4, 5, 6, 7, 9};

int main(void) {
  autocurve_safe_rtc_t rtc;

  /* Power on with random RTC memory: a normal start, which succeeds. */
  memset(&rtc, 0xA5, sizeof(rtc));
  assert(!autocurve_safe_boot(&rtc, image_a, true));
  autocurve_safe_begin(&rtc);
  assert(autocurve_safe_starting(&rtc));
  autocurve_safe_done(&rtc);
  assert(!autocurve_safe_starting(&rtc));
  /* A later restart (an update, a reset by the owner) starts normally. */
  assert(!autocurve_safe_boot(&rtc, image_a, false));

  /* Garbage that is not a loss of power still starts from nothing. */
  memset(&rtc, 0x5A, sizeof(rtc));
  assert(!autocurve_safe_boot(&rtc, image_a, false));

  /* The start never came back (a crash, a watchdog): safe from the next start on, every start,
   * until the power goes. */
  autocurve_safe_begin(&rtc);
  assert(autocurve_safe_boot(&rtc, image_a, false));
  assert(!autocurve_safe_starting(&rtc));
  assert(autocurve_safe_boot(&rtc, image_a, false));
  assert(!autocurve_safe_boot(&rtc, image_a, true));

  /* A failed start or check: safe, also after a further restart. */
  autocurve_safe_begin(&rtc);
  autocurve_safe_fail(&rtc);
  assert(!autocurve_safe_starting(&rtc));
  assert(autocurve_safe_boot(&rtc, image_a, false));
  assert(autocurve_safe_boot(&rtc, image_a, false));

  /* Another image (an update to a fix) tries again; the one before is not remembered. */
  assert(!autocurve_safe_boot(&rtc, image_b, false));
  assert(!autocurve_safe_boot(&rtc, image_a, false));

  /* A record whose check no longer matches its flags is not trusted. */
  autocurve_safe_fail(&rtc);
  rtc.flags = 0;
  assert(!autocurve_safe_boot(&rtc, image_a, false));
  autocurve_safe_fail(&rtc);
  rtc.flags = 7;
  rtc.check ^= 1;
  assert(!autocurve_safe_boot(&rtc, image_a, false));

  puts("autocurve_safe_test: ok");
  return 0;
}
