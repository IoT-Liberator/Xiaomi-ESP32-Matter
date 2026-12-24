#include "miot_map_3h.h"
#include "purifier_model.h"
#include "purifier_wire.h"
#ifndef MIOT_HOST_TEST
#include "sdkconfig.h"
#endif
#if defined(CONFIG_MCU_MIIO_EXT) || defined(MIOT_EXT_HOST_TEST)
#include "miot_ext.h"
#endif
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef MIOT_HOST_TEST
#include "esp_log.h"
#endif

static atomic_bool core_readback_ok;
static atomic_bool power_needs_readback;
static unsigned poll_phase;
static _Atomic(miot_map_event_sink_t) event_sink;
static void *event_sink_context;
void miot_map_set_event_sink(miot_map_event_sink_t sink, void *context) {
  atomic_store(&event_sink, NULL);
  event_sink_context = context;
  atomic_store(&event_sink, sink);
}
bool miot_map_power_readback_ready(void) {
  return !miot_uart_requests_pending() && !atomic_load(&power_needs_readback);
}

bool miot_map_readback_healthy(void) { return atomic_load(&core_readback_ok); }

typedef struct {
  uint16_t siid, piid;
  miot_mb3_type_t type;
  double min, max;
  bool writable;
} property_spec_t;

#if PURIFIER_COMPANION
/* Match the controller's wire profile, including its aliases. Some sensors can
 * be unavailable at runtime (for example filter life on the simulated boards). */
static const property_spec_t specs[] = {
    {PURIFIER_POWER, MB3_BOOL, 0, 1, true},
    {PURIFIER_FAULT, MB3_INTEGER, 0, PURIFIER_MODERN && !PURIFIER_FILTER_TAG ? 2 : 4, false},
    {PURIFIER_MODE, MB3_INTEGER, 0, PURIFIER_HAS_MANUAL ? 3 : 2, true},
    {PURIFIER_FAVORITE, MB3_INTEGER, 0, PURIFIER_LEVELS - 1, true},
    {PURIFIER_PM25, MB3_INTEGER, 0, PURIFIER_MODERN ? 1000 : 600, false},
    {PURIFIER_TEMPERATURE, MB3_NUMBER, -30, 100, false},
    {PURIFIER_HUMIDITY, MB3_INTEGER, 0, 100, false},
    {PURIFIER_FILTER_LIFE, MB3_INTEGER, 0, 100, false},
    {PURIFIER_FILTER_HOURS, MB3_INTEGER, 0, PURIFIER_MODERN ? 65000 : 15000, false},
    {PURIFIER_BUZZER, MB3_BOOL, 0, 1, true},
    {PURIFIER_BRIGHTNESS, MB3_INTEGER, 0, 2, true},
    {PURIFIER_LOCK, MB3_BOOL, 0, 1, true},
    {PURIFIER_RPM, MB3_INTEGER, 0, PURIFIER_MODERN ? UINT16_MAX : 3000, false},
    {PURIFIER_UNITS, MB3_INTEGER, 1, 2, true},
#if PURIFIER_MODERN
    {PURIFIER_PRESET, MB3_INTEGER, 1, 3, true},
    {2, 6, MB3_BOOL, 0, 1, true}, // Elite plasma, otherwise ionizer preference
#else
    {3, 1, MB3_INTEGER, 0, 500, false}, // Smartmi gas index
    {15, 13, MB3_BOOL, 0, 1, true},     // gestures
#endif
#if PURIFIER_MEB1
    {2, 7, MB3_BOOL, 0, 1, true}, // UV preference
#endif
#if PURIFIER_MEB1 || PURIFIER_VB4
    {3, 8, MB3_INTEGER, 1, 100, false}, // coarse index, not PM10 mass
    {3, 9, MB3_INTEGER, 0, 5, false},   // air-quality band
#endif
#if PURIFIER_MB5 || PURIFIER_VB4
    {9, 4, MB3_INTEGER, 0, 2000, false}, // target RPM
    {PURIFIER_DOOR, MB3_BOOL, 0, 1, false},
    {9, 9, MB3_INTEGER, 1, 3, true},             // manual level alias
    {4, 4, MB3_INTEGER, 0, 1000, false},         // filter days left
    {9, 2, MB3_INTEGER, 0, 2000, false},         // favorite RPM
    {9, 8, MB3_INTEGER, 0, 100, false},          // why the controller started
    {9, 10, MB3_INTEGER, -1, 2147483647, true},  // country, a dialling code
    {10, 1, MB3_INTEGER, 0, 65000, false},       // used filter hours, original firmware
    {11, 1, MB3_INTEGER, -1, 2147483647, false}, // cleaned air, original firmware
    {11, 2, MB3_INTEGER, -1, 2147483647, false},
    {11, 3, MB3_INTEGER, 0, 5, false},         // band of PM2.5 alone
    {11, 4, MB3_INTEGER, 0, 2147483647, true}, // countdown in seconds
    {12, 1, MB3_STRING, 0, 0, false},          // filter tag: UID and pages
    {12, 2, MB3_STRING, 0, 0, false},
    {12, 3, MB3_STRING, 0, 0, false},
    {12, 4, MB3_STRING, 0, 0, false},
    {12, 5, MB3_STRING, 0, 0, false},
#endif
#if PURIFIER_VB4
    {15, 1, MB3_INTEGER, 0, 11, true}, // favorite alias
    {9, 12, MB3_STRING, 0, 0, false},  // room areas of the favorite levels
#endif
};
#else
/* Curated core of MB3_MIOT_RESEARCH_PROFILE.json: the types Matter and the cloud report read.
 * Favorite 10:10 is 15 while the favorite speed is not one of the list's. */
static const property_spec_t specs[] = {
    {2, 1, MB3_INTEGER, 0, 5, false},     {2, 2, MB3_BOOL, 0, 1, true},
    {2, 4, MB3_INTEGER, 1, 3, true},      {2, 5, MB3_INTEGER, 0, 3, true},
    {3, 6, MB3_NUMBER, 0, 600, false},    {3, 7, MB3_INTEGER, 0, 100, false},
    {3, 8, MB3_NUMBER, -40, 125, false},  {4, 3, MB3_INTEGER, 0, 100, false},
    {4, 5, MB3_INTEGER, 0, 10000, false}, {5, 1, MB3_BOOL, 0, 1, true},
    {6, 1, MB3_INTEGER, 0, 2, true},      {7, 1, MB3_BOOL, 0, 1, true},
    {8, 1, MB3_STRING, 0, 0, false},      {10, 7, MB3_INTEGER, 300, 2300, false},
    {10, 8, MB3_INTEGER, 0, 3000, false}, {10, 9, MB3_INTEGER, 0, 3000, false},
    {10, 10, MB3_INTEGER, 0, 15, true},   {12, 1, MB3_INTEGER, 0, 2147483647, false},
    {13, 5, MB3_STRING, 0, 0, false},     {13, 7, MB3_INTEGER, 0, 2, false},
    {13, 9, MB3_INTEGER, 0, 65534, true}, {15, 5, MB3_BOOL, 0, 1, false},
    {15, 6, MB3_INTEGER, 0, 3, false},    {15, 10, MB3_INTEGER, 1, 3, false},
};
#endif

static const property_spec_t *find(uint16_t s, uint16_t i) {
  for (size_t n = 0; n < sizeof(specs) / sizeof(specs[0]); ++n)
    if (specs[n].siid == s && specs[n].piid == i)
      return &specs[n];
  return NULL;
}

#if !PURIFIER_COMPANION
/* PM2.5 (3:6): the stock spec's range is 0-600, and so is everything the ESP32 tells Xiaomi's
 * clients (miot_map_get). This project's MCU, armed on service 91, reports up to PURIFIER_PM_MAX
 * (1000 in its image), which Matter publishes. Called with the MIIO lock held. */
static bool wide_pm(void) {
#if defined(CONFIG_MCU_MIIO_EXT) || defined(MIOT_EXT_HOST_TEST)
  return miot_ext_state() == MIOT_EXT_ARMED;
#else
  return false;
#endif
}
#define STOCK_PM_MAX 600

static double spec_max(const property_spec_t *spec, bool wide) {
  if (wide && spec->siid == 3 && spec->piid == 6 && PURIFIER_PM_MAX > spec->max)
    return PURIFIER_PM_MAX;
  return spec->max;
}
#else
/* The four simulated controllers use a fixed PM range before and after the
 * service 91 probe. Only the 3H changes range when armed. */
static bool wide_pm(void) { return false; }
static double spec_max(const property_spec_t *spec, bool wide) {
  (void)wide;
  return spec->max;
}
#endif

static bool parse(const property_spec_t *spec, const char *s, double *number, bool wide) {
  if (!miot_scalar_valid(s))
    return false;
  if (spec->type == MB3_STRING)
    return s[0] == '"';
  if (spec->type == MB3_BOOL) {
    if (!strcmp(s, "true")) {
      *number = 1;
      return true;
    }
    if (!strcmp(s, "false")) {
      *number = 0;
      return true;
    }
    return false;
  }
  char *end;
  double v = strtod(s, &end);
  if (*end || !isfinite(v) || v < spec->min || v > spec_max(spec, wide) ||
      (spec->type == MB3_INTEGER && (strpbrk(s, ".eE") || floor(v) != v)))
    return false;
  *number = v;
  return true;
}

/* An answer of the MCU for a curated property is held to its type and range. */
static bool validate(void *context, const miot_property_t *p) {
  (void)context;
  const property_spec_t *spec = find(p->siid, p->piid);
  double v = 0;
#if PURIFIER_COMPANION
  /* The extension module separately validates its negotiated payloads. */
  if (!spec)
    return p->siid == 91;
#endif
  return !spec || parse(spec, p->value, &v, wide_pm());
}

/* A property without a curated type is still the MCU's to answer: its type follows its
 * spelling. */
static bool lexical(const char *s, miot_mb3_value_t *value) {
  char *end;
  if (!miot_scalar_valid(s))
    return false;
  value->number = 0;
  if (s[0] == '"') {
    value->type = MB3_STRING;
    return true;
  }
  if (!strcmp(s, "true") || !strcmp(s, "false")) {
    value->type = MB3_BOOL;
    value->number = s[0] == 't';
    return true;
  }
  value->number = strtod(s, &end);
  value->type = strpbrk(s, ".eE") ? MB3_NUMBER : MB3_INTEGER;
  return !*end && isfinite(value->number);
}

static bool event(void *context, uint16_t siid, uint16_t eiid, const miot_property_t *arguments,
                  size_t count) {
  (void)context;
#ifndef MIOT_HOST_TEST
  ESP_LOGI("miot_map", "MCU event %u:%u (%u arguments)", siid, eiid, (unsigned)count);
#endif
#if PURIFIER_COMPANION
  if (count)
    return false;
#if PURIFIER_MODERN
  if (siid != 9 || eiid < 1 || eiid > 5)
    return false;
#if PURIFIER_MEB1
  if (eiid == 3 || eiid == 4)
    return false;
#endif
#else
  if (!((siid == 8 && eiid == 1) || (siid == 9 && (eiid == 1 || eiid == 2))))
    return false;
#endif
#endif
  /* Events are delivered separately. No property cache or fault state is fabricated. */
  miot_map_event_sink_t sink = atomic_load(&event_sink);
  if (sink)
    sink(event_sink_context, siid, eiid, arguments, count);
  return true;
}

static void session_reset(void *context) {
  (void)context;
  atomic_store(&core_readback_ok, false);
  atomic_store(&power_needs_readback, true);
}
static bool matches(const miot_property_t *p, uint16_t siid, uint16_t piid) {
  return p->siid == siid && p->piid == piid;
}

/* The core of the readback is power and mode, both answered. A sensor the MCU cannot
 * read (an error code for PM2.5, temperature, humidity) does not make a working unit unhealthy;
 * it is reported as that property's error. */
static bool core_answered(const miot_request_t *r, const int32_t *status, bool *power) {
  bool mode = false;
  *power = false;
  if (!status || r->operation != MIOT_GET)
    return false;
  for (size_t i = 0; i < r->count; ++i) {
    *power |= matches(&r->properties[i], PURIFIER_POWER) && status[i] == 0;
    mode |= matches(&r->properties[i], PURIFIER_MODE) && status[i] == 0;
  }
  return *power && mode;
}
static bool recovery_ready(void *context, const miot_request_t *r, const int32_t *status) {
  bool power;
  (void)context;
  return core_answered(r, status, &power);
}
static void complete(void *context, const miot_request_t *request, miot_outcome_t outcome,
                     const int32_t *status) {
  (void)context;
  if (request->operation == MIOT_SET) {
    for (size_t i = 0; i < request->count; ++i)
      if (matches(&request->properties[i], PURIFIER_POWER))
        atomic_store(&power_needs_readback, true);
  }
  /* Either toggle may have changed the power state. */
  if (request->operation == MIOT_ACTION && request->properties[0].siid == (PURIFIER_MODERN ? 2 : 8))
    atomic_store(&power_needs_readback, true);
  if ((outcome == MIOT_DONE || outcome == MIOT_REJECTED) && request->operation == MIOT_GET) {
    bool power;
    bool core = core_answered(request, status, &power);
    if (power)
      atomic_store(&power_needs_readback, false);
    if (core)
      atomic_store(&core_readback_ok, true);
  }
#ifndef MIOT_HOST_TEST
  ESP_LOGI("miot_map", "MCU request %u:%u operation=%d outcome=%d", request->properties[0].siid,
           request->properties[0].piid, request->operation, outcome);
#else
  (void)request;
  (void)outcome;
#endif
}

#if PURIFIER_COMPANION
static bool validate_request(void *context, miot_operation_t op, const miot_property_t *p) {
  (void)context;
  return miot_map_refusal(op, p) == 0;
}
#else
/* 10:8 and 10:9 read back the measured rpm; a write sets the target, not the measurement. */
static bool set_is_value(void *context, const miot_property_t *property) {
  (void)context;
  return !(property->siid == 10 && (property->piid == 8 || property->piid == 9));
}

#endif

bool miot_map_init(void) {
  atomic_store(&core_readback_ok, false);
  atomic_store(&power_needs_readback, true);
  poll_phase = 0;
  /* The 3H keeps the stock pass-through policy for unlisted addresses. */
  const miot_callbacks_t callbacks = {.validate = validate,
#if PURIFIER_COMPANION
                                      .validate_request = validate_request,
#else
                                      .set_is_value = set_is_value,
#endif
                                      .event = event,
                                      .complete = complete,
                                      .session_reset = session_reset,
                                      .recovery_ready = recovery_ready};
  return miot_uart_init(&callbacks);
}

bool miot_map_decode_cached(const miot_cache_entry_t *entry, miot_mb3_value_t *value) {
  const property_spec_t *spec = find(entry->property.siid, entry->property.piid);
  double number = 0;
  /* The cache holds validated values only: one above 600 came from an armed MCU. */
  if (!value || !spec || !parse(spec, entry->property.value, &number, true))
    return false;
  value->type = spec->type;
  value->number = number;
  value->updated_ms = entry->updated_ms;
  strcpy(value->lexical, entry->property.value);
  return true;
}
bool miot_map_get(uint16_t s, uint16_t i, miot_mb3_value_t *value) {
  if (!value)
    return false;
  miot_cache_entry_t entry = {.property = {.siid = s, .piid = i}};
  uint32_t reference_ms;
  bool link_ok;
  miot_uart_snapshot(&entry, 1, &reference_ms, &link_ok);
  if (!miot_map_decode_cached(&entry, value)) {
    /* Outside the curated table the MCU's own answer is passed on as it is spelled. */
    if (find(s, i) || !lexical(entry.property.value, value))
      return false;
    value->updated_ms = entry.updated_ms;
    strcpy(value->lexical, entry.property.value);
  }
#if !PURIFIER_COMPANION
  else if (s == 3 && i == 6 && value->number > STOCK_PM_MAX) {
    value->number = STOCK_PM_MAX;
    snprintf(value->lexical, sizeof value->lexical, "%d", STOCK_PM_MAX);
  }
#endif
  value->reference_ms = reference_ms;
  return true;
}

size_t miot_map_property_count(void) { return sizeof(specs) / sizeof(specs[0]); }
bool miot_map_property_at(size_t index, uint16_t *siid, uint16_t *piid, miot_mb3_value_t *value) {
  if (index >= miot_map_property_count() || !siid || !piid || !value)
    return false;
  *siid = specs[index].siid;
  *piid = specs[index].piid;
  return miot_map_get(*siid, *piid, value);
}

bool miot_map_set(uint16_t s, uint16_t i, const char *lexical) {
  if (!lexical || strlen(lexical) > MIOT_VALUE_MAX)
    return false;
  miot_property_t p = {.siid = s, .piid = i};
  strcpy(p.value, lexical);
  return miot_uart_request(MIOT_SET, &p, 1);
}

bool miot_map_apply_power(bool on) { return miot_map_set(PURIFIER_POWER, on ? "true" : "false"); }
bool miot_map_apply_mode(uint8_t mode) {
  char v[4];
  snprintf(v, sizeof(v), "%u", mode);
  return miot_map_set(PURIFIER_MODE, v);
}
bool miot_map_apply_favorite_level(uint8_t level) {
  if (level >= PURIFIER_LEVELS)
    return false;
  miot_property_t p[2] = {{PURIFIER_MODE, "2"}, {PURIFIER_FAVORITE, ""}};
  snprintf(p[1].value, sizeof(p[1].value), "%u", level);
  return miot_uart_request(MIOT_SET, p, 2);
}

bool miot_map_poll(void) {
  static const miot_property_t core[] = {
      {PURIFIER_POWER, ""},  {PURIFIER_MODE, ""},     {PURIFIER_FAVORITE, ""},
      {PURIFIER_PM25, ""},   {PURIFIER_HUMIDITY, ""}, {PURIFIER_TEMPERATURE, ""},
      {PURIFIER_FAULT, ""},
#if PURIFIER_HAS_MANUAL
      {PURIFIER_PRESET, ""},
#endif
  };
  static const miot_property_t extra[] = {
#if !PURIFIER_COMPANION
      {PURIFIER_FILTER_LIFE, ""},
      {PURIFIER_FILTER_HOURS, ""},
#endif
      {PURIFIER_LOCK, ""},
      {PURIFIER_BRIGHTNESS, ""},
      {PURIFIER_RPM, ""},
      {PURIFIER_BUZZER, ""},
#if PURIFIER_COMPANION
      {PURIFIER_UNITS, ""},
#if PURIFIER_MB5 || PURIFIER_VB4
      {9, 4, ""},
      {PURIFIER_DOOR, ""},
#endif
#else
      {15, 6, ""},         {PURIFIER_DOOR, ""},
#endif
  };
#if PURIFIER_COMPANION
  /* Elite and Smartmi controllers have no filter life snapshot. Preserve explicit
   * GETs but keep their -4004 replies out of periodic status batches. */
  static const miot_property_t product[] = {
#if PURIFIER_ZA1
      {3, 1, ""},
      {15, 13, ""},
#else
      {2, 6, ""},
#if PURIFIER_MEB1
      {2, 7, ""},
#endif
#if PURIFIER_MEB1 || PURIFIER_VB4
      {3, 8, ""},
      {3, 9, ""},
#endif
#if PURIFIER_MB5 || PURIFIER_VB4
      {9, 9, ""},
#endif
#if PURIFIER_FILTER_TAG
      {PURIFIER_FILTER_LIFE, ""},
      {PURIFIER_FILTER_HOURS, ""},
      {PURIFIER_FILTER_DAYS, ""},
#endif
#if PURIFIER_VB4
      {15, 1, ""},
#endif
#endif
  };
  if (poll_phase == 5) {
    if (!miot_uart_request(MIOT_GET, product, sizeof(product) / sizeof(product[0])))
      return false;
    poll_phase = 0;
    return true;
  }
#endif
  bool extras = poll_phase == 2;
#if !PURIFIER_COMPANION
  /* The batch is full: the target speed takes the place of the reset cause every other time. */
  static bool target;
  if (extras) {
    miot_property_t batch[sizeof(extra) / sizeof(extra[0])];
    memcpy(batch, extra, sizeof(extra));
    if (target)
      for (size_t i = 0; i < sizeof(batch) / sizeof(batch[0]); ++i)
        if (matches(&batch[i], 15, 6))
          batch[i] = (miot_property_t){PURIFIER_TARGET_RPM, ""};
    if (!miot_uart_request(MIOT_GET, batch, sizeof(batch) / sizeof(batch[0])))
      return false;
    target = !target;
    poll_phase = 0;
    return true;
  }
#endif
  bool queued =
      miot_uart_request(MIOT_GET, extras ? extra : core,
                        extras ? sizeof(extra) / sizeof(extra[0]) : sizeof(core) / sizeof(core[0]));
  if (queued)
    poll_phase = (poll_phase + 1) % (PURIFIER_COMPANION ? 6 : 3);
  return queued;
}

int32_t miot_map_refusal(miot_operation_t op, const miot_property_t *value) {
  if (!value)
    return -4003;
  if (op == MIOT_SET &&
      (!memchr(value->value, 0, sizeof(value->value)) || !miot_scalar_valid(value->value)))
    return -4005;
#if PURIFIER_COMPANION
  /* Match the companion controller's error codes, including per-item errors
   * in mixed batches. Service 91 has its own validator in the controller. */
  if (op == MIOT_ACTION) {
    if (PURIFIER_MODERN && (matches(value, 2, 1) || matches(value, 9, 1) || matches(value, 9, 2)))
      return 0;
    return -4003;
  }
  if (value->siid == 91)
    return 0;
  const property_spec_t *spec = find(value->siid, value->piid);
  if (!spec)
    return op == MIOT_GET ? -4001 : -4003;
  if (op == MIOT_SET) {
    if (!spec->writable)
      return -4002;
    double number;
    if (!parse(spec, value->value, &number, false))
      return -4005;
  }
#endif
  return 0;
}
