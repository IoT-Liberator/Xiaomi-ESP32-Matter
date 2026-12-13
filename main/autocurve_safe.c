#include "autocurve_safe.h"
#include "boot_health_core.h"
#include <stddef.h>
#include <string.h>

#define RTC_MAGIC 0x53434141u /* "AACS" */
#define STARTING 1u
#define SAFE 2u

static uint32_t check(const autocurve_safe_rtc_t *rtc) {
  return boot_health_crc32(rtc, offsetof(autocurve_safe_rtc_t, check));
}

static void put(autocurve_safe_rtc_t *rtc, uint32_t flags) {
  rtc->flags = flags;
  rtc->check = check(rtc);
}

bool autocurve_safe_boot(autocurve_safe_rtc_t *rtc, const uint8_t *image, bool power_lost) {
  bool valid = !power_lost && rtc->magic == RTC_MAGIC && rtc->check == check(rtc) &&
               !memcmp(rtc->image, image, AUTOCURVE_SAFE_ID_BYTES) && rtc->flags <= SAFE + STARTING;
  if (!valid) {
    memset(rtc, 0, sizeof(*rtc));
    rtc->magic = RTC_MAGIC;
    memcpy(rtc->image, image, AUTOCURVE_SAFE_ID_BYTES);
    put(rtc, 0);
  } else if (rtc->flags & STARTING) {
    put(rtc, SAFE);
  }
  return (rtc->flags & SAFE) != 0;
}

void autocurve_safe_begin(autocurve_safe_rtc_t *rtc) { put(rtc, rtc->flags | STARTING); }

void autocurve_safe_done(autocurve_safe_rtc_t *rtc) { put(rtc, rtc->flags & ~STARTING); }

void autocurve_safe_fail(autocurve_safe_rtc_t *rtc) { put(rtc, SAFE); }

bool autocurve_safe_starting(const autocurve_safe_rtc_t *rtc) {
  return (rtc->flags & STARTING) != 0;
}
