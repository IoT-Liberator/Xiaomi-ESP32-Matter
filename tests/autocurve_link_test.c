/* Host tests for the curve on the MIIO link: autocurve_link over service 91
 * (docs/MIIO_EXTENSIONS.md section 5), through the MIIO engine with a scripted MCU. The UART port
 * (main/mcu_port.c) is not linked: each turn here is one of its turns. */

#include "autocurve_link.h"
#include "mcu_link.h"
#include "miot_uart_ext.h"

#include <stdio.h>
#include <string.h>

#define CHECK(cond)                                                                                \
  do {                                                                                             \
    if (!(cond)) {                                                                                 \
      fprintf(stderr, "fail %s:%d: %s\n", __FILE__, __LINE__, #cond);                              \
      return 1;                                                                                    \
    }                                                                                              \
  } while (0)

static autocurve_state_t state;
static unsigned commits;
static bool commit_ok = true;
static char wire[2048];
static uint32_t clock_ms;

static bool commit(void) {
  ++commits;
  return commit_ok;
}
static bool output(void *ctx, const char *bytes, size_t n) {
  (void)ctx;
  if (strlen(wire) + n >= sizeof wire)
    return false;
  strncat(wire, bytes, n);
  return true;
}
static void mcu_says(const char *line, uint32_t now) {
  wire[0] = 0;
  clock_ms = now;
  miot_uart_test_feed(line, now);
}
/* One turn of the port. */
static void turn(uint32_t now) {
  clock_ms = now;
  miot_uart_test_tick(now);
  autocurve_link_poll(now);
}
/* The MCU polls: the line the ESP32 answers, without its CR. */
static const char *poll_line(uint32_t now) {
  static char line[600];
  turn(now);
  mcu_says("get_down\r", now);
  snprintf(line, sizeof line, "%s", wire);
  line[strcspn(line, "\r")] = 0;
  return line;
}
static void reply(const char *line, uint32_t now);
/* The MCU's last 91:30, the answer to a read; empty: -4004. */
static char last_curve[128];
static bool answer_reads = true;
/* The next request of service 91, or NULL after `down none` (whatever else is skipped, and with
 * answer_reads a read of 91:30 is answered as the MCU would). */
static const char *next_request(uint32_t *now) {
  for (int i = 0; i < 8; ++i) {
    const char *line;
    *now += 600; /* the engine sends one request per 500 ms */
    line = poll_line(*now);
    if (answer_reads && !strcmp(line, "down get_properties 91 30")) {
      char result[160];
      if (last_curve[0])
        snprintf(result, sizeof result, "result 91 30 0 %s\r", last_curve);
      else
        snprintf(result, sizeof result, "result 91 30 -4004\r");
      reply(result, *now);
      continue;
    }
    if (!strcmp(line, "down get_properties 91 12 91 14")) { /* the sensor's fan and kind */
      reply("result 91 12 -4004 91 14 -4004\r", *now);
      continue;
    }
    if (!strncmp(line, "down get_properties 91 ", 23) ||
        !strncmp(line, "down set_properties 91 ", 23))
      return line;
    if (!strcmp(line, "down none"))
      return NULL;
  }
  return NULL;
}
static void reply(const char *line, uint32_t now) {
  mcu_says(line, now);
  turn(now);
}
/* `result 91 <piid> <code>` for the request in `request`. */
static void answer(const char *request, int code, uint32_t now) {
  char line[64];
  unsigned piid = 0;
  sscanf(request, "down %*s 91 %u", &piid);
  snprintf(line, sizeof line, "result 91 %u %d\r", piid, code);
  reply(line, now);
}

typedef struct {
  bool power, active, avg;
  unsigned mode, gen, cause, avg_x10;
  unsigned rev[2], gamma[2], cap[2];
  int offset[2];
} curve_t;
static curve_t curve_now(bool active, unsigned mode, unsigned gen) {
  curve_t c;
  memset(&c, 0, sizeof c);
  c.power = true;
  c.active = active;
  c.mode = mode;
  c.gen = gen;
  c.gamma[0] = c.gamma[1] = 100;
  c.cap[0] = c.cap[1] = 5;
  return c;
}
static void with_sets(curve_t *c) {
  for (int i = 0; i < 2; ++i) {
    c->rev[i] = state.set[i].rev;
    c->gamma[i] = state.set[i].params.gamma_x100;
    c->offset[i] = state.set[i].params.offset;
    c->cap[i] = state.set[i].params.cap;
  }
}
static void curve_value(const curve_t *c, char *out, size_t size) {
  char avg[8] = "-";
  if (c->avg)
    snprintf(avg, sizeof avg, "%u", c->avg_x10);
  snprintf(out, size, "\"%u,%u,%u,%u,%u,%u,%u,%d,%u,%u,%u,%d,%u,%s,0,0\"", c->power, c->mode,
           c->gen, c->cause, c->active, c->rev[0], c->gamma[0], c->offset[0], c->cap[0], c->rev[1],
           c->gamma[1], c->offset[1], c->cap[1], avg);
}
static void report(const curve_t *c, uint32_t now) {
  char value[128], line[160];
  curve_value(c, value, sizeof value);
  snprintf(last_curve, sizeof last_curve, "%s", value);
  snprintf(line, sizeof line, "properties_changed 91 30 %s\r", value);
  reply(line, now);
}
/* The set the request carries is the state's. */
static bool sets_curve(const char *request, unsigned set) {
  char want[64];
  snprintf(want, sizeof want, "down set_properties 91 31 \"%u,%u,%u,%d,%u\"", set,
           state.set[set].rev, state.set[set].params.gamma_x100, state.set[set].params.offset,
           state.set[set].params.cap);
  if (!request || strcmp(request, want))
    fprintf(stderr, "want [%s] got [%s]\n", want, request ? request : "(none)");
  return request && !strcmp(request, want);
}

/* The MCU found, probed and armed with `caps`. */
static int init(uint32_t now, unsigned caps) {
  char line[96];
  const char *request;
  wire[0] = 0;
  miot_uart_test_io(output, NULL);
  CHECK(mcu_link_init());
  last_curve[0] = 0;
  answer_reads = true;
  autocurve_defaults(&state);
  commits = 0;
  commit_ok = true;
  autocurve_link_init(&state, commit);
  mcu_says("get_down\r", now); /* the network state */
  request = next_request(&now);
  CHECK(request && !strcmp(request, "down get_properties 91 1"));
  reply("result 91 1 0 1\r", now);
  request = next_request(&now);
  CHECK(request && !strncmp(request, "down get_properties 91 2 ", 25));
  snprintf(line, sizeof line,
           "result 91 2 0 %u 91 3 0 0 91 4 -4004 91 5 -4004 91 6 -4004 91 10 -4004 91 11 -4004 "
           "91 13 -4004\r",
           caps);
  reply(line, now);
  now += 600;
  CHECK(!strcmp(poll_line(now), "down get_properties 91 12 91 14"));
  reply("result 91 12 -4004 91 14 -4004\r", now);
  clock_ms = now;
  return 0;
}

/* An MCU without the curve capability: the host stays H2 and sends nothing of the curve. */
static int test_ineligible(void) {
  uint32_t now = 1000;
  CHECK(init(now, MIOT_EXT_CAP_PAIRING) == 0);
  now = clock_ms;
  autocurve_link_group_started();
  turn(now);
  CHECK(autocurve_link_host() == AUTOCURVE_H2);
  now += AUTOCURVE_FIRST_STATE_MS;
  CHECK(!next_request(&now));
  CHECK(commits == 0);
  CHECK(autocurve_link_program(true, 2) == -1);
  return 0;
}

/* A stock MCU: plain MIIO, H1. */
static int test_stock(void) {
  uint32_t now = 3000;
  const char *request;
  wire[0] = 0;
  miot_uart_test_io(output, NULL);
  CHECK(mcu_link_init());
  autocurve_defaults(&state);
  autocurve_link_init(&state, commit);
  autocurve_link_group_started();
  mcu_says("get_down\r", now);
  request = next_request(&now);
  CHECK(request && !strcmp(request, "down get_properties 91 1"));
  reply("result 91 1 -4001\r", now);
  CHECK(autocurve_link_host() == AUTOCURVE_H1);
  CHECK(!next_request(&now));
  return 0;
}

/* Eligible: both sets go out after the first curve state and the group's start, are confirmed by
 * a curve state with their revisions, and the host reaches S3. */
static int load_sets(uint32_t *now) {
  const char *request;
  curve_t c;
  turn(*now);
  CHECK(autocurve_link_host() == AUTOCURVE_H3);
  c = curve_now(true, AUTOCURVE_MODE_AUTO, 5);
  report(&c, *now);
  CHECK(!next_request(now)); /* the group has not started */
  CHECK(commits == 0);
  autocurve_link_group_started();
  CHECK(commits == 1); /* revisions for a fresh state, stored before anything is sent */
  CHECK(state.set[0].rev != 0 && state.set[1].rev != 0);
  for (unsigned i = 0; i < 2; i++) {
    request = next_request(now);
    CHECK(sets_curve(request, i));
    answer(request, 0, *now);
  }
  with_sets(&c);
  report(&c, *now + 10);
  *now += 10;
  CHECK(autocurve_link_host() == AUTOCURVE_S3);
  return 0;
}

static int test_load_and_switch(void) {
  uint32_t now = 10000;
  const char *request;
  char want[80];
  curve_t c;
  CHECK(init(now, MIOT_EXT_CAP_PAIRING | MIOT_EXT_CAP_CURVES) == 0);
  now = clock_ms;
  CHECK(load_sets(&now) == 0);
  /* Night on from a Matter command: both sets get a new revision, then after the quiet time
   * Auto -> Sleep under the generation of the moment of the change. */
  state.f_night = true;
  autocurve_revise(&state, false);
  autocurve_link_switch_changed(false, false, now);
  for (unsigned i = 0; i < 2; i++) {
    request = next_request(&now);
    CHECK(sets_curve(request, i));
    answer(request, 0, now);
  }
  c = curve_now(true, AUTOCURVE_MODE_AUTO, 5);
  with_sets(&c);
  report(&c, now);
  request = next_request(&now);
  snprintf(want, sizeof want, "down set_properties 91 32 \"1,5,1,%u,0\"", state.set[1].rev);
  CHECK(request && !strcmp(request, want));
  /* An intent came first on the MCU: Stale (-4006), and nothing is sent again. */
  answer(request, MIOT_EXT_STALE, now);
  CHECK(!next_request(&now));
  return 0;
}

/* Unsupported while the MCU's curve is inactive; the set goes out again once it is active. A
 * curve result never reaches a MIIO ticket, and a ticket's never reaches the curve. */
static int test_unsupported_and_routing(void) {
  uint32_t now = 20000;
  const char *request;
  miot_property_t set = {.siid = 7, .piid = 1, .value = "true"};
  miot_tracked_result_t result;
  uint32_t ticket;
  curve_t c;
  CHECK(init(now, MIOT_EXT_CAP_CURVES) == 0);
  now = clock_ms;
  c = curve_now(false, AUTOCURVE_MODE_AUTO, 1);
  report(&c, now);
  autocurve_link_group_started();
  ticket = mcu_link_request_tracked(MIOT_SET, &set, 1);
  CHECK(ticket && !(ticket & MIOT_EXT_TAG));
  now += 600;
  CHECK(!strcmp(poll_line(now), "down set_properties 7 1 true"));
  reply("result 7 1 0\r", now);
  CHECK(mcu_link_take_result(ticket, &result) && result.outcome == MIOT_DONE);
  for (unsigned i = 0; i < 2; i++) {
    request = next_request(&now);
    CHECK(sets_curve(request, i));
    answer(request, MIOT_EXT_UNSUPPORTED, now);
  }
  CHECK(autocurve_link_host() == AUTOCURVE_S2);
  CHECK(!next_request(&now));
  c.active = true;
  report(&c, now);
  request = next_request(&now);
  CHECK(sets_curve(request, 0));
  return 0;
}

/* The curve state is read every 10 s; 25 s without one asks for a new probe. */
static int test_read_and_silence(void) {
  uint32_t now = 30000;
  const char *request;
  CHECK(init(now, MIOT_EXT_CAP_CURVES) == 0);
  answer_reads = false;
  now = clock_ms;
  autocurve_link_group_started();
  turn(now);
  /* No report at all: GetCurveState after 2 s, three times, besides the periodic read. */
  for (int i = 0; i < 6; ++i) {
    now += AUTOCURVE_FIRST_STATE_MS;
    request = next_request(&now);
    if (request) {
      CHECK(!strcmp(request, "down get_properties 91 30"));
      reply("result 91 30 -4004\r", now);
    }
  }
  CHECK(!autocurve_link_take_reset());
  turn(now += AUTOCURVE_SILENCE_MS);
  CHECK(autocurve_link_take_reset());
  CHECK(!autocurve_link_take_reset());
  return 0;
}

/* Program actions: in S3 one write of 91:33 under the last generation; without the curve the
 * caller's path. */
static int test_program(void) {
  uint32_t now = 60000;
  const char *request;
  curve_t c;
  uint16_t avg = 0;
  CHECK(init(now, MIOT_EXT_CAP_CURVES) == 0);
  now = clock_ms;
  CHECK(load_sets(&now) == 0);
  c = curve_now(true, AUTOCURVE_MODE_AUTO, 21);
  with_sets(&c);
  report(&c, now);
  CHECK(!autocurve_link_pm_average(now, &avg)); /* none in the report */
  c.avg = true;
  c.avg_x10 = 123;
  report(&c, now);
  CHECK(autocurve_link_pm_average(now, &avg) && avg == 123);
  CHECK(!autocurve_link_pm_average(now + AUTOCURVE_SILENCE_MS + 1, &avg)); /* stale */
  CHECK(autocurve_link_program(true, 2) == 1);
  request = next_request(&now);
  CHECK(request && !strcmp(request, "down set_properties 91 33 \"21,1,2\""));
  answer(request, MIOT_EXT_STALE, now); /* the panel won: nothing again */
  CHECK(!next_request(&now));
  CHECK(autocurve_link_program(false, 0) == 1);
  request = next_request(&now);
  CHECK(request && !strcmp(request, "down set_properties 91 33 \"21,0,-\""));
  answer(request, 0, now);
  return 0;
}

int main(void) {
  CHECK(test_ineligible() == 0);
  CHECK(test_stock() == 0);
  CHECK(test_load_and_switch() == 0);
  CHECK(test_unsupported_and_routing() == 0);
  CHECK(test_read_and_silence() == 0);
  CHECK(test_program() == 0);
  puts("autocurve link tests passed");
  return 0;
}
