#include "miot_ext.h"
#include "air_session.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* This module's own requests: MIOT_EXT_TAG | MIOT_EXT_OWN | kind. */
enum { OWN_PROBE = 1, OWN_INFO = 2, OWN_PAIRING = 3, OWN_IDENTIFY = 4, OWN_SENSOR = 5 };
#define RESULTS 8
#define PAIRING_MAX_S 900u
#define IDENTIFY_MAX_S 600u
/* The capabilities of the particle sensor (bits 4, 8, 16) appear only after its first frame, a few
 * seconds after the MCU's start: the read after arming is repeated this often. */
#define INFO_REFRESH_MS 60000u

static struct {
  miot_ext_state_t state;
  uint32_t generation;
  bool probe_inflight, info_wanted, info_inflight;
  bool sensor_wanted, sensor_inflight; /* what did not fit in the first read */
  uint32_t info_ms;
  int32_t probed_version; /* 91:1 of the probe in flight, -1 none */
  miot_ext_info_t info;
  /* The pairing code: wanted until `deadline`, and whether this arming has it. */
  bool pair_want, pair_sent, pair_hide, pair_inflight;
  bool pair_timer; /* the want is a timer alone, no code */
  char pair_manual[22];
  char pair_payload[65];
  uint32_t pair_deadline;
  /* Identify (91:21): the seconds last asked for, until `id_deadline`, and whether to send. */
  bool id_dirty, id_inflight;
  uint16_t id_seconds;
  uint32_t id_deadline;
  bool curve_new;
  autocurve_report_t curve;
  miot_ext_result_t results[RESULTS];
  uint8_t result_head, result_count;
} ext;

static void clear_info(void) {
  memset(&ext.info, 0, sizeof ext.info);
  ext.info.pm1 = ext.info.pm10 = ext.info.sensor_fan = -1;
}

void miot_ext_init(void) {
  air_restart();
  memset(&ext, 0, sizeof ext);
  ext.probed_version = -1;
  clear_info();
}

void miot_ext_restart(void) {
  air_restart();
  if (ext.state == MIOT_EXT_ARMED)
    ++ext.generation;
  ext.state = MIOT_EXT_UNKNOWN;
  ext.info_wanted = ext.sensor_wanted = false;
  ext.pair_sent = false;
  ext.pair_hide = false;              /* the MCU wiped the code itself */
  ext.id_dirty = ext.id_seconds != 0; /* what is left of it, after the MCU stopped it */
  ext.curve_new = false;
  clear_info();
}

miot_ext_state_t miot_ext_state(void) { return ext.state; }
uint32_t miot_ext_generation(void) { return ext.generation; }
void miot_ext_info(miot_ext_info_t *out) { *out = ext.info; }

static bool own(miot_ext_enqueue_t enqueue, void *ctx, miot_operation_t op,
                const miot_property_t *values, size_t count, unsigned kind) {
  return enqueue(ctx, op, values, count, MIOT_EXT_TAG | MIOT_EXT_OWN | kind);
}

static uint32_t left_s(uint32_t deadline, uint32_t now) {
  int32_t left = (int32_t)(deadline - now);
  if (left <= 0)
    return 0;
  return ((uint32_t)left + 999u) / 1000u;
}

void miot_ext_tick(uint32_t now, miot_ext_enqueue_t enqueue, void *ctx) {
  if (air_reprobe_needed())
    miot_ext_restart();
  if (ext.state == MIOT_EXT_UNKNOWN && !ext.probe_inflight) {
    const miot_property_t probe = {.siid = MIOT_EXT_SIID, .piid = 1};
    ext.probed_version = -1;
    if (own(enqueue, ctx, MIOT_GET, &probe, 1, OWN_PROBE)) {
      ext.probe_inflight = true;
      ext.state = MIOT_EXT_PROBING;
    }
    return;
  }
  if (ext.state != MIOT_EXT_ARMED)
    return;
  if (ext.info.read && !ext.info_wanted && !ext.info_inflight &&
      now - ext.info_ms >= INFO_REFRESH_MS)
    ext.info_wanted = true;
  if (ext.info_wanted && !ext.info_inflight) {
    static const uint8_t ids[] = {2, 3, 4, 5, 6, 10, 11, 13};
    miot_property_t values[sizeof ids];
    memset(values, 0, sizeof values);
    for (size_t i = 0; i < sizeof ids; ++i) {
      values[i].siid = MIOT_EXT_SIID;
      values[i].piid = ids[i];
    }
    if (own(enqueue, ctx, MIOT_GET, values, sizeof ids, OWN_INFO)) {
      ext.info_inflight = true;
      ext.info_ms = now;
    }
    /* The pairing code does not wait for a repeated read. */
    if (!ext.info.read)
      return;
  }
  if (ext.sensor_wanted && !ext.sensor_inflight && !ext.info_inflight) {
    const miot_property_t values[] = {{.siid = MIOT_EXT_SIID, .piid = 12},
                                      {.siid = MIOT_EXT_SIID, .piid = 14}};
    ext.sensor_inflight = own(enqueue, ctx, MIOT_GET, values, 2, OWN_SENSOR);
  }
  if (ext.info.read && ext.id_dirty && !ext.id_inflight) {
    uint32_t left = ext.id_seconds ? left_s(ext.id_deadline, now) : 0;
    if (!(ext.info.caps & MIOT_EXT_CAP_IDENTIFY) || (ext.id_seconds && !left)) {
      ext.id_dirty = false; /* an MCU without it, or over already */
    } else {
      miot_property_t value = {.siid = MIOT_EXT_SIID, .piid = 21};
      snprintf(value.value, sizeof value.value, "%u", (unsigned)left);
      if (own(enqueue, ctx, MIOT_SET, &value, 1, OWN_IDENTIFY)) {
        ext.id_inflight = true;
        ext.id_dirty = false;
      }
    }
  }
  if (ext.pair_want && left_s(ext.pair_deadline, now) == 0) {
    ext.pair_want = false; /* the MCU hid it itself */
    ext.pair_sent = false;
  }
  if (!ext.info.read || ext.pair_inflight || !(ext.info.caps & MIOT_EXT_CAP_PAIRING))
    return;
  /* An MCU without the timer shows nothing for an admin's window (a code it showed is hidden). */
  bool want = ext.pair_want && (!ext.pair_timer || (ext.info.caps & MIOT_EXT_CAP_WINDOW_TIMER));
  if ((want && !ext.pair_sent) || (!want && ext.pair_hide)) {
    miot_property_t value = {.siid = MIOT_EXT_SIID, .piid = 20};
    if (want) {
      uint32_t left = left_s(ext.pair_deadline, now);
      if (left > PAIRING_MAX_S)
        left = PAIRING_MAX_S;
      if (ext.pair_timer)
        snprintf(value.value, sizeof value.value, "\"%u\"", (unsigned)left);
      else
        snprintf(value.value, sizeof value.value, "\"%u,%s,%s\"", (unsigned)left, ext.pair_manual,
                 ext.pair_payload);
    } else {
      strcpy(value.value, "\"\"");
    }
    if (own(enqueue, ctx, MIOT_SET, &value, 1, OWN_PAIRING)) {
      ext.pair_inflight = true;
      if (want)
        ext.pair_sent = true;
      ext.pair_hide = false; /* a set replaces what the panel showed */
    }
  }
}

bool miot_ext_pairing(const char *qr, const char *manual, uint16_t timeout_s, uint32_t now) {
  size_t manual_len, qr_len;
  if (!qr || !manual) {
    if (ext.pair_want && ext.pair_sent)
      ext.pair_hide = true;
    ext.pair_want = ext.pair_sent = ext.pair_timer = false;
    memset(ext.pair_manual, 0, sizeof ext.pair_manual);
    memset(ext.pair_payload, 0, sizeof ext.pair_payload);
    if (!timeout_s)
      return true;
    /* A timer alone (no code), for an admin's window: replaces whatever was wanted. */
    if (timeout_s > PAIRING_MAX_S)
      return false;
    ext.pair_deadline = now + (uint32_t)timeout_s * 1000u;
    ext.pair_want = ext.pair_timer = true; /* pair_hide stays: a code shown is still to go */
    return true;
  }
  manual_len = strlen(manual);
  qr_len = strlen(qr);
  if (timeout_s == 0 || timeout_s > PAIRING_MAX_S || (manual_len != 11 && manual_len != 21) ||
      qr_len == 0 || qr_len >= sizeof ext.pair_payload)
    return false;
  for (size_t i = 0; i < manual_len; ++i)
    if (manual[i] < '0' || manual[i] > '9')
      return false;
  for (size_t i = 0; i < qr_len; ++i)
    if (qr[i] < 33 || qr[i] > 126 || qr[i] == ',' || qr[i] == '"' || qr[i] == '\\')
      return false;
  memcpy(ext.pair_manual, manual, manual_len + 1);
  memcpy(ext.pair_payload, qr, qr_len + 1);
  ext.pair_deadline = now + (uint32_t)timeout_s * 1000u;
  ext.pair_want = true;
  ext.pair_sent = false;
  ext.pair_hide = false;
  ext.pair_timer = false;
  return true;
}

void miot_ext_identify(uint16_t seconds, uint32_t now) {
  if (seconds > IDENTIFY_MAX_S)
    seconds = IDENTIFY_MAX_S;
  ext.id_seconds = seconds;
  ext.id_deadline = now + (uint32_t)seconds * 1000u;
  ext.id_dirty = true;
}

/* A decimal integer within [min, max]; `-` is absent when `absent` is given. */
static bool field(const char **s, long min, long max, long *out, bool *absent) {
  const char *p = *s;
  char *end;
  long v;
  if (absent && p[0] == '-' && (p[1] == ',' || p[1] == '"')) {
    *absent = true;
    *s = p + 1;
    return true;
  }
  if (absent)
    *absent = false;
  if (!((*p >= '0' && *p <= '9') || (*p == '-' && p[1] >= '0' && p[1] <= '9')))
    return false;
  v = strtol(p, &end, 10);
  if (end == p || v < min || v > max)
    return false;
  *out = v;
  *s = end;
  return true;
}

static bool next(const char **s, char separator) {
  if (**s != separator)
    return false;
  ++*s;
  return true;
}

bool miot_ext_parse_curve(const char *value, autocurve_report_t *out) {
  const char *s = value;
  long v[16];
  bool avg_absent = false;
  static const long range[16][2] = {
      {0, 1},   {0, 3},     {0, 65535}, {0, 255},    {0, 1},   {0, 65535}, {0, 65535}, {-128, 127},
      {0, 255}, {0, 65535}, {0, 65535}, {-128, 127}, {0, 255}, {0, 65535}, {0, 65535}, {0, 65535}};
  if (!s || !next(&s, '"'))
    return false;
  for (int i = 0; i < 16; ++i) {
    if (i && !next(&s, ','))
      return false;
    if (!field(&s, range[i][0], range[i][1], &v[i], i == 13 ? &avg_absent : NULL))
      return false;
  }
  if (!next(&s, '"') || *s)
    return false;
  memset(out, 0, sizeof *out);
  out->power = v[0] != 0;
  out->mode = (uint8_t)v[1];
  out->mode_gen = (uint16_t)v[2];
  out->last_mode_cause = (uint8_t)v[3];
  out->curve_active = v[4] != 0;
  for (int set = 0; set < 2; ++set) {
    out->set[set].rev = (uint16_t)v[5 + 4 * set];
    out->set[set].params.gamma_x100 = (uint16_t)v[6 + 4 * set];
    out->set[set].params.offset = (int8_t)v[7 + 4 * set];
    out->set[set].params.cap = (uint8_t)v[8 + 4 * set];
  }
  out->avg_valid = !avg_absent;
  out->avg_x10 = avg_absent ? 0 : (uint16_t)v[13];
  out->curve_target = (uint16_t)v[14];
  out->ramp_cmd = (uint16_t)v[15];
  return true;
}

/* A quoted string of `len` characters from `allowed` (NULL: any but a quote), copied unquoted. */
static bool quoted(const char *value, char *out, size_t cap, size_t min, size_t max,
                   const char *allowed) {
  size_t n = strlen(value);
  if (n < 2 || value[0] != '"' || value[n - 1] != '"' || n - 2 < min || n - 2 > max || n - 2 >= cap)
    return false;
  for (size_t i = 1; i + 1 < n; ++i)
    if (value[i] == '"' || value[i] == '\\' || (allowed && !strchr(allowed, value[i])))
      return false;
  memcpy(out, value + 1, n - 2);
  out[n - 2] = 0;
  return true;
}

static bool number(const char *value, long min, long max, long *out) {
  const char *s = value;
  return field(&s, min, max, out, NULL) && !*s;
}

void miot_ext_property(const miot_property_t *p, uint32_t now) {
  long v;
  (void)now;
  if (p->siid != MIOT_EXT_SIID)
    return;
  switch (p->piid) {
  case 1:
    if (ext.probe_inflight)
      ext.probed_version = number(p->value, 0, 65535, &v) ? (int32_t)v : -1;
    break;
  case 2:
    ext.info.caps = number(p->value, 0, 65535, &v) ? (uint32_t)v : 0;
    break;
  case 3:
    ext.info.has_faults = number(p->value, 0, 65535, &v);
    ext.info.faults = ext.info.has_faults ? (uint16_t)v : 0;
    break;
  case 4: {
    char text[24];
    char *end;
    unsigned long len, crc;
    ext.info.has_image = false;
    if (!quoted(p->value, text, sizeof text, 10, 19, "0123456789abcdef,"))
      break;
    len = strtoul(text, &end, 10);
    if (end == text || *end != ',' || strlen(end + 1) != 8)
      break;
    crc = strtoul(end + 1, &end, 16);
    if (*end || len == 0 || len > 0xffffffffu)
      break;
    ext.info.image_len = (uint32_t)len;
    ext.info.image_crc32 = (uint32_t)crc;
    ext.info.has_image = true;
    break;
  }
  case 5:
    if (!quoted(p->value, ext.info.version, sizeof ext.info.version, 7, 22, "0123456789abcdef.+"))
      ext.info.version[0] = 0;
    break;
  case 6:
    if (!quoted(p->value, ext.info.uid, sizeof ext.info.uid, 24, 24, "0123456789abcdef"))
      ext.info.uid[0] = 0;
    break;
  case 10:
  case 11: {
    /* -4004 or anything that is not a reading: absent */
    bool ok = number(p->value, 0, 1000, &v);
    if (p->piid == 10) {
      ext.info.has_pm1 = ok;
      ext.info.pm1 = ok ? (int32_t)v : -1;
    } else {
      ext.info.has_pm10 = ok;
      ext.info.pm10 = ok ? (int32_t)v : -1;
    }
    break;
  }
  case 12:
    ext.info.sensor_fan = number(p->value, 0, 65535, &v) ? (int32_t)v : -1;
    break;
  case 14:
    if (!quoted(p->value, ext.info.sensor, sizeof ext.info.sensor, 3, 3, "H234") ||
        strncmp(ext.info.sensor, "H4", 2))
      ext.info.sensor[0] = 0;
    break;
  case 13:
    if (!quoted(p->value, ext.info.serial, sizeof ext.info.serial, 20, 20, "0123456789abcdef"))
      ext.info.serial[0] = 0;
    break;
  case 30:
    if (ext.state == MIOT_EXT_ARMED && miot_ext_parse_curve(p->value, &ext.curve))
      ext.curve_new = true;
    break;
  default:
    break; /* an id this image does not use */
  }
}

/* The code of the property at `index`, -1 when there is none. */
static int32_t code_at(const int32_t *status, size_t index) { return status ? status[index] : -1; }

bool miot_ext_complete(const miot_request_t *r, miot_outcome_t outcome, const int32_t *status) {
  uint32_t id = r->completion_id;
  if (!(id & MIOT_EXT_TAG))
    return false;
  if (id & MIOT_EXT_OWN) {
    switch (id & ~(MIOT_EXT_TAG | MIOT_EXT_OWN)) {
    case OWN_PROBE:
      ext.probe_inflight = false;
      if (ext.state != MIOT_EXT_PROBING)
        break; /* a restart came first: asked again */
      if (outcome == MIOT_CANCELLED || (outcome == MIOT_EXPIRED && !r->sent)) {
        /* Never answered, or never asked: an MCU that does not poll (the bootloader while it copies
         * an update, for longer than MIOT_RPC_MS) has said nothing about itself. Asked again. */
        ext.state = MIOT_EXT_UNKNOWN;
      } else if (outcome == MIOT_DONE && code_at(status, 0) == 0 &&
                 ext.probed_version >= MIOT_EXT_VERSION) {
        ext.state = MIOT_EXT_ARMED;
        ++ext.generation;
        ext.info_wanted = true;
        ext.pair_sent = false;
      } else {
        /* An error, a negative code or no answer: plain MIIO until the MCU starts again. */
        ext.state = MIOT_EXT_ABSENT;
        air_negotiate(0);
      }
      break;
    case OWN_INFO:
      ext.info_inflight = false;
      /* A negative code for one of them is that one absent; a lost answer is asked again. */
      if (ext.state == MIOT_EXT_ARMED && (outcome == MIOT_DONE || outcome == MIOT_REJECTED)) {
        air_negotiate(ext.probed_version == MIOT_EXT_VERSION && !code_at(status, 0) ? ext.info.caps
                                                                                    : 0);
        if (code_at(status, 5))
          ext.info.has_pm1 = false;
        if (code_at(status, 6))
          ext.info.has_pm10 = false;
        ext.info_wanted = false;
        ext.info.read = ext.sensor_wanted = true;
      }
      break;
    case OWN_SENSOR:
      ext.sensor_inflight = false;
      /* An MCU without them answers with negative codes, and is asked again with the next read. */
      if (outcome == MIOT_DONE || outcome == MIOT_REJECTED) {
        ext.sensor_wanted = false;
        if (code_at(status, 0))
          ext.info.sensor_fan = -1;
        if (code_at(status, 1))
          ext.info.sensor[0] = 0;
      }
      break;
    case OWN_PAIRING:
      ext.pair_inflight = false;
      /* Refused (-4005): not sent again until the code changes. Lost: sent again. */
      if (outcome != MIOT_DONE && outcome != MIOT_REJECTED) {
        if (ext.pair_want)
          ext.pair_sent = false;
        else if (r->properties[0].value[0] == 0 || !strcmp(r->properties[0].value, "\"\""))
          ext.pair_hide = true;
      }
      break;
    case OWN_IDENTIFY:
      ext.id_inflight = false;
      /* Refused (-4005): left. Lost: what is left is sent again. */
      if (outcome != MIOT_DONE && outcome != MIOT_REJECTED)
        ext.id_dirty = true;
      break;
    default:
      break;
    }
    return true;
  }
  if (ext.result_count == RESULTS) {
    /* The oldest result is lost: its owner's own timeout ends it. */
    ext.result_head = (uint8_t)((ext.result_head + 1) % RESULTS);
    --ext.result_count;
  }
  {
    miot_ext_result_t *slot = &ext.results[(ext.result_head + ext.result_count) % RESULTS];
    slot->tag = id & MIOT_EXT_USER_MASK;
    slot->outcome = outcome;
    slot->code = (outcome == MIOT_DONE || outcome == MIOT_REJECTED) ? code_at(status, 0) : -1;
    ++ext.result_count;
  }
  return true;
}

bool miot_ext_take_curve(autocurve_report_t *out) {
  if (!ext.curve_new)
    return false;
  ext.curve_new = false;
  *out = ext.curve;
  return true;
}

bool miot_ext_take_result(miot_ext_result_t *out) {
  if (!ext.result_count)
    return false;
  *out = ext.results[ext.result_head];
  ext.result_head = (uint8_t)((ext.result_head + 1) % RESULTS);
  --ext.result_count;
  return true;
}
