/* Volatile Amicro for the separate lab image. No UART, timer, network or OS dependencies. */
#include "bench_peer.h"
#include <string.h>

enum { Status, Fault, Mode, Water, Fan, Battery, Charging, Mop, Fields };
enum { Idle = 1, Running = 2, Paused = 3, Dock = 5, Seeking = 6 };
static const uint8_t ids[Fields][2] = {{2, 1}, {2, 2}, {2, 4}, {2, 5},
                                       {2, 6}, {3, 1}, {3, 2}, {16, 1}};
static struct {
  uint32_t last_poll, seeking_since;
  uint8_t values[Fields];
  bool polled, dirty, sent_result;
  char frame[BENCH_PEER_FRAME_MAX];
  size_t pending;
} peer;

void bench_peer_init(void) {
  memset(&peer, 0, sizeof peer);
  peer.values[Status] = Idle;
  peer.values[Mode] = 1;
  peer.values[Water] = 2;
  peer.values[Fan] = 1;
  peer.values[Battery] = 84;
  peer.dirty = true;
}

/* Each decimal follows exactly one space in downstream frames produced by miot_protocol.c. */
static bool number(const char **at, const char *end, uint16_t *value) {
  const char *p = *at;
  if (p == end || *p++ != ' ' || p == end || *p < '0' || *p > '9')
    return false;
  unsigned v = 0;
  while (p < end && *p >= '0' && *p <= '9') {
    v = v * 10 + (unsigned)(*p++ - '0');
    if (v > UINT16_MAX)
      return false;
  }
  *value = (uint16_t)v;
  *at = p;
  return true;
}

/* Up to eight pairs. The longest possible reply is "result" + 8 times
 * " 65535 65535 -4003" + CR. Keep formatting off the libc printf stack. */
_Static_assert(BENCH_PEER_FRAME_MAX >= 6 + 8 * 18 + 1, "MIoT result buffer");
static char *append(char *out, uint16_t value) {
  char digits[5];
  unsigned n = 0;
  do {
    digits[n++] = (char)('0' + value % 10);
    value /= 10;
  } while (value);
  *out++ = ' ';
  while (n)
    *out++ = digits[--n];
  return out;
}

static void queue(char *end) {
  *end++ = '\r';
  peer.pending = (size_t)(end - peer.frame);
}

static void report(void) {
  if (!peer.dirty)
    return;
  memcpy(peer.frame, "properties_changed", 18);
  char *out = peer.frame + 18;
  for (unsigned i = 0; i < Fields; ++i) {
    out = append(out, ids[i][0]);
    out = append(out, ids[i][1]);
    out = append(out, peer.values[i]);
  }
  queue(out);
  peer.dirty = false;
}

static void change(uint8_t status) {
  peer.values[Status] = status;
  peer.values[Charging] = status == Dock;
  peer.dirty = true;
}

static bool action(uint16_t s, uint16_t id, uint32_t now) {
  uint8_t state = peer.values[Status];
  if (s == 6 && id == 1)
    return true; /* Identify completes without changing the cleaning state. */
  if (s == 2 && id == 1)
    change(Running);
  else if (s == 2 && id == 2 && (state == Running || state == Paused))
    change(state == Running ? Paused : Idle);
  else if (s == 13 && id == 1 && state != Dock) {
    change(Seeking);
    peer.seeking_since = now;
  } else if (s == 13 && id == 2 && state == Seeking)
    change(Paused);
  else
    return false;
  return true;
}

static bool prefix(const char **at, const char *end, const char *text) {
  const size_t n = strlen(text);
  if ((size_t)(end - *at) < n || memcmp(*at, text, n))
    return false;
  *at += n;
  return true;
}

bool bench_peer_receive(const char *line, size_t length, uint32_t now_ms) {
  if (!line || !length || line[length - 1] != '\r' || peer.pending)
    return false;
  const char *p = line, *end = line + length - 1;
  if (prefix(&p, end, "ok") && p == end) {
    if (peer.sent_result)
      report();
    peer.sent_result = false;
    return true;
  }
  peer.sent_result = false;
  if (prefix(&p, end, "error") && p == end)
    return true;
  if (!prefix(&p, end, "down "))
    return false;
  if ((prefix(&p, end, "none") && p == end) || prefix(&p, end, "MIIO_net_change ")) {
    report();
    return true;
  }

  bool act = prefix(&p, end, "action");
  bool set = !act && prefix(&p, end, "set_properties");
  if (!act && !set && !prefix(&p, end, "get_properties"))
    return false;
  uint8_t staged[Fields];
  memcpy(staged, peer.values, sizeof staged);
  bool changed = false;
  memcpy(peer.frame, "result", 6);
  char *out = peer.frame + 6;
  unsigned count = 0;
  do {
    uint16_t s, id, v = 0;
    if (++count > 8 || !number(&p, end, &s) || !s || !number(&p, end, &id) || !id ||
        (set && !number(&p, end, &v)) || (act && p != end))
      return false;
    out = append(out, s);
    out = append(out, id);
    unsigned i = 0;
    while (i < Fields && (ids[i][0] != s || ids[i][1] != id))
      ++i;
    bool accepted = i < Fields;
    if (act)
      accepted = action(s, id, now_ms);
    else if (set) {
      accepted = (i == Mode || i == Water || i == Fan) && v <= 3 && (v || i == Fan);
      if (accepted) {
        staged[i] = (uint8_t)v;
        changed = true;
      }
    }
    if (!accepted) {
      memcpy(out, " -4003", 6);
      out += 6;
    } else {
      out = append(out, 0);
      if (!set && !act)
        out = append(out, peer.values[i]);
    }
  } while (p < end);
  if (changed) {
    memcpy(peer.values, staged, sizeof staged);
    peer.dirty = true;
  }
  queue(out);
  peer.sent_result = true;
  return true;
}

size_t bench_peer_next(char *out, size_t capacity, uint32_t now_ms) {
  if (!out)
    return 0;
  if (peer.values[Status] == Seeking && now_ms - peer.seeking_since >= 12000)
    change(Dock);
  if (peer.pending) {
    size_t n = peer.pending;
    if (capacity < n)
      return 0;
    memcpy(out, peer.frame, n);
    peer.pending = 0;
    return n;
  }
  static const char poll[] = "get_down\r";
  if (capacity < sizeof poll - 1 || (peer.polled && now_ms - peer.last_poll < 500))
    return 0;
  peer.last_poll = now_ms;
  peer.polled = true;
  memcpy(out, poll, sizeof poll - 1);
  return sizeof poll - 1;
}
