#include "autocurve_switch.h"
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
  *seq = f->seq = 100 + f->sent;
  return true;
}

static fake_t fake;
static autocurve_switch_t sw;
static autocurve_switch_view_t view;

static void setup(uint8_t mode) {
  memset(&fake, 0, sizeof(fake));
  autocurve_switch_port_t port = {&fake, fake_send};
  autocurve_switch_init(&sw, &port);
  memset(&view, 0, sizeof(view));
  view.host = AUTOCURVE_S3;
  view.have_report = true;
  view.mcu.power = true;
  view.mcu.mode = mode;
  view.mcu.mode_gen = 40;
  view.mcu.curve_active = true;
  view.sets_confirmed = true;
  view.set[0].rev = 7;
  view.set[1].rev = 9;
}

/* A switch change: the view before it, then the new contexts. */
static void change(bool away, bool night, uint32_t now) {
  autocurve_switch_changed(&sw, &view, now);
  view.f_away = away;
  view.f_night = night;
}

/* The MCU's CurveState after the switch it was sent. */
static void read_back(uint8_t mode) {
  view.mcu.mode = mode;
  view.mcu.last_mode_cause = 1;
  autocurve_switch_report(&sw, &view.mcu);
}

int main(void) {
  /* Night on in Auto: Sleep, after 300 ms of quiet, with the generation of the first change and
   * the sleep set's revision. */
  setup(AUTOCURVE_MODE_AUTO);
  change(false, true, 1000);
  autocurve_switch_tick(&sw, &view, 1299);
  assert(fake.sent == 0 && autocurve_switch_busy(&sw));
  autocurve_switch_tick(&sw, &view, 1300);
  assert(fake.sent == 1 && fake.mode == AUTOCURVE_MODE_SLEEP && fake.gen == 40);
  assert(fake.set == AUTOCURVE_SET_SLEEP && fake.rev == 9);
  autocurve_switch_result(&sw, fake.seq, AUTOCURVE_ACK);
  assert(autocurve_switch_busy(&sw));
  read_back(AUTOCURVE_MODE_SLEEP);
  assert(!autocurve_switch_busy(&sw) && autocurve_switch_from_context(&view.mcu));

  /* Away on over Night: Auto with the auto set. */
  change(true, true, 2000);
  autocurve_switch_tick(&sw, &view, 2300);
  assert(fake.sent == 2 && fake.mode == AUTOCURVE_MODE_AUTO && fake.set == AUTOCURVE_SET_AUTO);
  assert(fake.rev == 7);

  /* Away on and off within 300 ms: no net change, nothing. */
  setup(AUTOCURVE_MODE_AUTO);
  change(true, false, 1000);
  change(false, false, 1200);
  autocurve_switch_tick(&sw, &view, 1400);
  assert(fake.sent == 0);
  autocurve_switch_tick(&sw, &view, 1500);
  assert(fake.sent == 0 && !autocurve_switch_busy(&sw));

  /* Night on while the sets wait for confirmation, then Away on and off: Sleep once confirmed. */
  setup(AUTOCURVE_MODE_AUTO);
  view.sets_confirmed = false;
  change(false, true, 1000);
  autocurve_switch_tick(&sw, &view, 1400);
  change(true, true, 1500);
  change(false, true, 1600);
  autocurve_switch_tick(&sw, &view, 5000);
  assert(fake.sent == 0 && autocurve_switch_busy(&sw));
  view.sets_confirmed = true;
  autocurve_switch_tick(&sw, &view, 5100);
  assert(fake.sent == 1 && fake.mode == AUTOCURVE_MODE_SLEEP && fake.gen == 40);

  /* A panel press in the window, even one that only reaffirms the mode, moves the MCU's
   * generation: nothing. A later change after the window switches normally. */
  setup(AUTOCURVE_MODE_AUTO);
  change(false, true, 1000);
  view.mcu.mode_gen = 41;
  autocurve_switch_report(&sw, &view.mcu);
  autocurve_switch_tick(&sw, &view, 1400);
  assert(fake.sent == 0);
  change(false, false, 2000);
  change(false, true, 2100); /* net change against the state before 2000: none */
  autocurve_switch_tick(&sw, &view, 2500);
  assert(fake.sent == 0);
  change(true, true, 3000);
  change(false, true, 3050);
  view.f_night = true;
  change(false, false, 3100);
  autocurve_switch_tick(&sw, &view, 3500);
  assert(fake.sent == 0); /* Night on to Night off: Auto, already the mode */
  view.mcu.mode = AUTOCURVE_MODE_SLEEP;
  view.f_night = true;
  change(false, false, 4100);
  autocurve_switch_tick(&sw, &view, 4400);
  assert(fake.sent == 1 && fake.mode == AUTOCURVE_MODE_AUTO && fake.gen == 41);
  /* The press raced the switch on the MCU: Stale, never sent again. */
  autocurve_switch_result(&sw, fake.seq, AUTOCURVE_NACK_STALE);
  assert(!autocurve_switch_busy(&sw));
  autocurve_switch_tick(&sw, &view, 9000);
  assert(fake.sent == 1);

  /* In flight: Night on sent, Night off before the read-back: after the read-back and the
   * debounce, Auto. */
  setup(AUTOCURVE_MODE_AUTO);
  change(false, true, 1000);
  autocurve_switch_tick(&sw, &view, 1300);
  assert(fake.sent == 1);
  change(false, false, 1350);
  autocurve_switch_tick(&sw, &view, 1700);
  assert(fake.sent == 1); /* waits for the read-back */
  autocurve_switch_result(&sw, fake.seq, AUTOCURVE_ACK);
  read_back(AUTOCURVE_MODE_SLEEP);
  autocurve_switch_tick(&sw, &view, 1710);
  assert(fake.sent == 2 && fake.mode == AUTOCURVE_MODE_AUTO);
  /* Night off and on within 300 ms after the read-back: nothing. */
  autocurve_switch_result(&sw, fake.seq, AUTOCURVE_ACK);
  read_back(AUTOCURVE_MODE_AUTO);
  view.f_night = true;
  view.mcu.mode = AUTOCURVE_MODE_SLEEP;
  change(false, false, 3000);
  change(false, true, 3100);
  autocurve_switch_tick(&sw, &view, 3500);
  assert(fake.sent == 2);

  /* Cancellations while one is in flight: zero later context commands. A profile edit or a
   * recovery that changes a switch: the mode stays where the sent switch took it. */
  setup(AUTOCURVE_MODE_AUTO);
  change(false, true, 1000);
  autocurve_switch_tick(&sw, &view, 1300);
  change(false, false, 1350);
  autocurve_switch_cancel(&sw);
  autocurve_switch_result(&sw, fake.seq, AUTOCURVE_ACK);
  read_back(AUTOCURVE_MODE_SLEEP);
  autocurve_switch_tick(&sw, &view, 2000);
  assert(fake.sent == 1);
  /* A user intent likewise, and it is sent after the switch by its own path. */
  change(false, true, 3000);
  autocurve_switch_cancel(&sw);
  autocurve_switch_tick(&sw, &view, 3500);
  assert(fake.sent == 1);

  /* Conditions that end the change with nothing: off, another mode, external Auto. */
  setup(AUTOCURVE_MODE_AUTO);
  view.mcu.power = false;
  change(false, true, 1000);
  autocurve_switch_tick(&sw, &view, 1300);
  assert(fake.sent == 0 && !autocurve_switch_busy(&sw));
  view.mcu.power = true;
  view.mcu.mode = 2; /* Favorite */
  change(false, false, 2000);
  autocurve_switch_tick(&sw, &view, 2300);
  assert(fake.sent == 0 && !autocurve_switch_busy(&sw));
  view.mcu.mode = AUTOCURVE_MODE_AUTO;
  view.external_auto = true;
  change(false, true, 3000);
  autocurve_switch_tick(&sw, &view, 3300);
  assert(fake.sent == 0 && !autocurve_switch_busy(&sw));

  /* Outside S3 a change is saved and never switches, not even once S3 is reached. */
  setup(AUTOCURVE_MODE_AUTO);
  view.host = AUTOCURVE_S2;
  change(false, true, 1000);
  view.host = AUTOCURVE_S3;
  autocurve_switch_tick(&sw, &view, 2000);
  assert(fake.sent == 0);
  /* The session ends with a switch in flight: forgotten. */
  view.mcu.mode = AUTOCURVE_MODE_SLEEP;
  change(false, false, 3000);
  autocurve_switch_tick(&sw, &view, 3300);
  assert(fake.sent == 1);
  autocurve_switch_reset(&sw);
  assert(!autocurve_switch_busy(&sw));
  /* A late answer is ignored. */
  autocurve_switch_result(&sw, fake.seq, AUTOCURVE_ACK);
  assert(!autocurve_switch_busy(&sw));

  puts("autocurve_switch_test: ok");
  return 0;
}
