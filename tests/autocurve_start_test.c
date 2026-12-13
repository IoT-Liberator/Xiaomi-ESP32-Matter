#include "autocurve_start.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
  unsigned sent;
  uint8_t mode;
  uint16_t gen, rev;
  autocurve_set_t set;
  uint32_t seq;
} fake_t;

static bool fake_send(void *ctx, uint8_t mode, uint16_t gen, autocurve_set_t set, uint16_t rev,
                      uint32_t *seq) {
  fake_t *f = ctx;
  ++f->sent;
  f->mode = mode;
  f->gen = gen;
  f->set = set;
  f->rev = rev;
  *seq = f->seq = 50 + f->sent;
  return true;
}

static fake_t fake;
static autocurve_start_t start;
static autocurve_report_t mcu;

static void setup(bool power, uint8_t mode) {
  memset(&fake, 0, sizeof(fake));
  autocurve_start_port_t port = {&fake, fake_send};
  autocurve_start_init(&start, &port);
  memset(&mcu, 0, sizeof(mcu));
  mcu.power = power;
  mcu.mode = mode;
  mcu.mode_gen = 12;
  mcu.curve_active = true;
}

int main(void) {
  /* Not S3: today's behaviour. */
  setup(true, AUTOCURVE_MODE_SLEEP);
  assert(autocurve_start_admit(&start, AUTOCURVE_S2, false, false, &mcu, false) ==
         AUTOCURVE_FAN_TODAY);
  assert(autocurve_start_admit(&start, AUTOCURVE_H1, false, false, &mcu, false) ==
         AUTOCURVE_FAN_TODAY);
  /* In Sleep: stays in Sleep. In Favorite: Auto. */
  assert(autocurve_start_admit(&start, AUTOCURVE_S3, false, true, &mcu, false) ==
         AUTOCURVE_FAN_KEEP_SLEEP);
  mcu.mode = 2;
  assert(autocurve_start_admit(&start, AUTOCURVE_S3, false, true, &mcu, false) ==
         AUTOCURVE_FAN_SET_AUTO);
  /* Another mutation not read back yet: Busy, no effect. */
  assert(autocurve_start_admit(&start, AUTOCURVE_S3, false, true, &mcu, true) ==
         AUTOCURVE_FAN_BUSY);
  assert(fake.sent == 0);

  /* Off: one SetModeIf(start = true) in the desired mode, after its set is confirmed, with the
   * generation seen at admission. */
  setup(false, 2);
  assert(autocurve_start_admit(&start, AUTOCURVE_S3, false, true, &mcu, false) ==
         AUTOCURVE_FAN_START);
  assert(autocurve_start_busy(&start));
  /* A second write while the first waits: Busy, still exactly one start. */
  assert(autocurve_start_admit(&start, AUTOCURVE_S3, false, true, &mcu, false) ==
         AUTOCURVE_FAN_BUSY);
  autocurve_start_tick(&start, false, 3);
  assert(fake.sent == 0);
  autocurve_start_tick(&start, true, 3);
  assert(fake.sent == 1 && fake.mode == AUTOCURVE_MODE_SLEEP && fake.set == AUTOCURVE_SET_SLEEP);
  assert(fake.gen == 12 && fake.rev == 3);
  autocurve_start_tick(&start, true, 3);
  assert(fake.sent == 1);
  /* Busy until the read-back, also for the second write. */
  assert(autocurve_start_admit(&start, AUTOCURVE_S3, false, true, &mcu, false) ==
         AUTOCURVE_FAN_BUSY);
  autocurve_start_result(&start, fake.seq, AUTOCURVE_ACK);
  assert(autocurve_start_busy(&start));
  autocurve_start_report(&start);
  assert(!autocurve_start_busy(&start) && fake.sent == 1);
  /* Away over Night: the auto set. */
  setup(false, AUTOCURVE_MODE_SLEEP);
  assert(autocurve_start_admit(&start, AUTOCURVE_S3, true, true, &mcu, false) ==
         AUTOCURVE_FAN_START);
  autocurve_start_tick(&start, true, 8);
  assert(fake.mode == AUTOCURVE_MODE_AUTO && fake.set == AUTOCURVE_SET_AUTO);

  /* A panel press before the start reaches the MCU: Stale, the purifier stays off, no retry. */
  setup(false, 2);
  autocurve_start_admit(&start, AUTOCURVE_S3, false, false, &mcu, false);
  autocurve_start_tick(&start, true, 4);
  autocurve_start_result(&start, fake.seq, AUTOCURVE_NACK_STALE);
  assert(!autocurve_start_busy(&start));
  autocurve_start_tick(&start, true, 4);
  assert(fake.sent == 1);
  /* A late answer for another frame is ignored. */
  autocurve_start_result(&start, 999, AUTOCURVE_ACK);
  assert(!autocurve_start_busy(&start));

  /* A profile edit or a new intent before sending: zero frames. */
  setup(false, 2);
  autocurve_start_admit(&start, AUTOCURVE_S3, false, false, &mcu, false);
  autocurve_start_cancel(&start);
  autocurve_start_tick(&start, true, 4);
  assert(fake.sent == 0 && !autocurve_start_busy(&start));
  /* The confirmation never comes: abandoned with the session. */
  autocurve_start_admit(&start, AUTOCURVE_S3, false, false, &mcu, false);
  autocurve_start_reset(&start);
  autocurve_start_tick(&start, true, 4);
  assert(fake.sent == 0);

  puts("autocurve_start_test: ok");
  return 0;
}
