#pragma once
/* Safe mode for Operating Profiles. A failed or interrupted start leaves the server out
 * on subsequent boots of the same image until power is lost. The caller owns the RTC
 * record and restart (docs/AUTO_CURVE.md). */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AUTOCURVE_SAFE_ID_BYTES 8u

typedef struct {
  uint32_t magic;
  uint8_t image[AUTOCURVE_SAFE_ID_BYTES]; /* the image the flags belong to */
  uint32_t flags;
  uint32_t check;
} autocurve_safe_rtc_t;

/* At each start, before the endpoints: whether this start is in safe mode. A record not sealed,
 * a loss of power (`power_lost`) or another image starts from nothing; a start that was still
 * running when the unit restarted turns into safe mode. */
bool autocurve_safe_boot(autocurve_safe_rtc_t *rtc, const uint8_t *image, bool power_lost);
/* The start of the endpoints begins: until autocurve_safe_done(), a restart means safe mode. */
void autocurve_safe_begin(autocurve_safe_rtc_t *rtc);
/* The start of the endpoints and its check succeeded. */
void autocurve_safe_done(autocurve_safe_rtc_t *rtc);
/* The start failed: safe mode from the next start on. The caller restarts. */
void autocurve_safe_fail(autocurve_safe_rtc_t *rtc);
/* Begun and neither done nor failed. */
bool autocurve_safe_starting(const autocurve_safe_rtc_t *rtc);

#ifdef __cplusplus
}
#endif
