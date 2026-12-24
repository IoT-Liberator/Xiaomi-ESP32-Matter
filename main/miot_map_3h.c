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

/* Which models have a property, as bits of PURIFIER_ID_. */
#define ON(id) (1u << (id))
#define MB3 ON(PURIFIER_ID_MB3)
#define MEB1 ON(PURIFIER_ID_MEB1)
#define MB5 ON(PURIFIER_ID_MB5)
#define VB4 ON(PURIFIER_ID_VB4)
#define ZA1 ON(PURIFIER_ID_ZA1)
#define TAG (MB5 | VB4)
#define MODERN (MEB1 | TAG)
typedef struct {
  uint8_t siid, piid;
  uint8_t models;
  uint8_t type : 4, writable : 1; /* miot_mb3_type_t */
  int32_t min, max;
} property_spec_t;

/* The controllers' wire profiles, including their aliases. Some values can be unavailable at
 * runtime (filter life without a readable tag). The 3H's rows are the curated core of
 * MB3_MIOT_RESEARCH_PROFILE.json: the types Matter and the cloud report read. Its favorite 10:10
 * is 15 while the favorite speed is not one of the list's. */
static const property_spec_t specs[] = {
    {2, 1, MB3, MB3_INTEGER, false, 0, 5},
    {2, 2, MB3, MB3_BOOL, true, 0, 1},
    {2, 4, MB3, MB3_INTEGER, true, 1, 3},
    {2, 5, MB3, MB3_INTEGER, true, 0, 3},
    {3, 6, MB3, MB3_NUMBER, false, 0, 600},
    {3, 7, MB3, MB3_INTEGER, false, 0, 100},
    {3, 8, MB3, MB3_NUMBER, false, -40, 125},
    {4, 3, MB3, MB3_INTEGER, false, 0, 100},
    {4, 5, MB3, MB3_INTEGER, false, 0, 10000},
    {5, 1, MB3, MB3_BOOL, true, 0, 1},
    {6, 1, MB3, MB3_INTEGER, true, 0, 2},
    {7, 1, MB3, MB3_BOOL, true, 0, 1},
    {8, 1, MB3, MB3_STRING, false, 0, 0},
    {10, 7, MB3, MB3_INTEGER, false, 300, 2300},
    {10, 8, MB3, MB3_INTEGER, false, 0, 3000},
    {10, 9, MB3, MB3_INTEGER, false, 0, 3000},
    {10, 10, MB3, MB3_INTEGER, true, 0, 15},
    {12, 1, MB3, MB3_INTEGER, false, 0, INT32_MAX},
    {13, 5, MB3, MB3_STRING, false, 0, 0},
    {13, 7, MB3, MB3_INTEGER, false, 0, 2},
    {13, 9, MB3, MB3_INTEGER, true, 0, 65534},
    {15, 5, MB3, MB3_BOOL, false, 0, 1},
    {15, 6, MB3, MB3_INTEGER, false, 0, 3},
    {15, 10, MB3, MB3_INTEGER, false, 1, 3},

    {2, 1, MODERN | ZA1, MB3_BOOL, true, 0, 1},
    {2, 2, MEB1, MB3_INTEGER, false, 0, 2},
    {2, 2, TAG | ZA1, MB3_INTEGER, false, 0, 4},

    {2, 4, MODERN, MB3_INTEGER, true, 0, 3},
    {2, 5, MODERN, MB3_INTEGER, true, 1, 3},
    {2, 6, MODERN, MB3_BOOL, true, 0, 1}, /* Elite plasma, otherwise ionizer preference */
    {3, 1, MODERN, MB3_INTEGER, false, 0, 100},
    {3, 4, MODERN, MB3_INTEGER, false, 0, 1000},
    {3, 7, MODERN, MB3_NUMBER, false, -30, 100},
    {4, 1, MODERN, MB3_INTEGER, false, 0, 100},
    {4, 3, MODERN, MB3_INTEGER, false, 0, 65000},
    {6, 1, MODERN, MB3_BOOL, true, 0, 1},
    {8, 1, MODERN, MB3_BOOL, true, 0, 1},
    {9, 1, MODERN, MB3_INTEGER, false, 0, UINT16_MAX},
    {13, 2, MODERN, MB3_INTEGER, true, 0, 2},

    {2, 7, MEB1, MB3_BOOL, true, 0, 1}, /* UV preference */
    {14, 1, MEB1, MB3_INTEGER, true, 0, 14},
    {15, 1, MEB1, MB3_INTEGER, true, 1, 2},
    {3, 8, MEB1 | VB4, MB3_INTEGER, false, 1, 100}, /* coarse index, not PM10 mass */
    {3, 9, MEB1 | VB4, MB3_INTEGER, false, 0, 5},   /* air-quality band */

    {9, 5, TAG, MB3_INTEGER, true, 0, 11},
    {9, 6, TAG, MB3_BOOL, false, 0, 1},
    {14, 1, TAG, MB3_INTEGER, true, 1, 2},
    {9, 4, TAG, MB3_INTEGER, false, 0, 2000},         /* target RPM */
    {9, 9, TAG, MB3_INTEGER, true, 1, 3},             /* manual level alias */
    {4, 4, TAG, MB3_INTEGER, false, 0, 1000},         /* filter days left */
    {9, 2, TAG, MB3_INTEGER, true, 0, 2300},          /* favorite RPM, also one off the list */
    {9, 8, TAG | MEB1, MB3_INTEGER, false, 0, 100},   /* why the controller started */
    {9, 10, TAG, MB3_INTEGER, true, -1, INT32_MAX},   /* country, a dialling code */
    {10, 1, TAG | MEB1, MB3_INTEGER, true, 0, 65000}, /* used filter hours; Elite: write only */
    {11, 1, TAG, MB3_INTEGER, false, -1, INT32_MAX},  /* cleaned air in m3 */
    {11, 2, TAG, MB3_INTEGER, false, -1, INT32_MAX},
    {11, 3, TAG, MB3_INTEGER, false, 0, 5},               /* band of PM2.5 alone */
    {11, 4, TAG | MEB1, MB3_INTEGER, true, 0, INT32_MAX}, /* countdown in seconds */
    {12, 1, MODERN, MB3_STRING, false, 0, 0},             /* filter tag: UID and pages */
    {12, 2, TAG, MB3_STRING, false, 0, 0},
    {12, 3, MODERN, MB3_STRING, false, 0, 0},
    {12, 4, TAG, MB3_STRING, false, 0, 0},
    {12, 5, TAG, MB3_STRING, false, 0, 0},
    {15, 1, VB4, MB3_INTEGER, true, 0, 11},       /* favorite alias */
    {9, 12, VB4 | MEB1, MB3_STRING, false, 0, 0}, /* room areas of the favorite levels */

    {2, 5, ZA1, MB3_INTEGER, true, 0, 2},
    {3, 1, ZA1, MB3_INTEGER, false, 0, 500}, /* gas index */
    {3, 6, ZA1, MB3_INTEGER, false, 0, 600},
    {3, 7, ZA1, MB3_INTEGER, false, 0, 100},
    {3, 8, ZA1, MB3_NUMBER, false, -30, 100},
    {4, 3, ZA1, MB3_INTEGER, false, 0, 100},
    {4, 5, ZA1, MB3_INTEGER, false, 0, 15000},
    {5, 1, ZA1, MB3_BOOL, true, 0, 1},
    {6, 1, ZA1, MB3_INTEGER, true, 0, 2},
    {7, 1, ZA1, MB3_BOOL, true, 0, 1},
    {10, 10, ZA1, MB3_INTEGER, true, 0, 14},
    {10, 11, ZA1, MB3_INTEGER, false, 0, 3000},
    {15, 13, ZA1, MB3_BOOL, true, 0, 1}, /* gestures */
    {16, 1, ZA1, MB3_INTEGER, true, 1, 2},
    {9, 1, ZA1, MB3_INTEGER, false, 0, 65000},       /* hours a filter lasts */
    {9, 2, ZA1, MB3_INTEGER, true, 0, 65000},        /* used filter hours */
    {12, 1, ZA1, MB3_INTEGER, false, -1, INT32_MAX}, /* seconds switched on */
    {13, 1, ZA1, MB3_INTEGER, false, -1, INT32_MAX}, /* cleaned air in m3 */
    {13, 2, ZA1, MB3_INTEGER, false, -1, INT32_MAX}, /* mean of the PM2.5 samples */
    {13, 4, ZA1, MB3_STRING, false, 0, 0},           /* band limits of PM2.5 */
    {13, 8, ZA1, MB3_INTEGER, false, 0, 5},
    {14, 1, ZA1, MB3_STRING, false, 0, 0}, /* filter tag: UID and pages */
    {14, 2, ZA1, MB3_STRING, false, 0, 0},
    {14, 3, ZA1, MB3_STRING, false, 0, 0},
    {14, 4, ZA1, MB3_STRING, false, 0, 0},
    {14, 5, ZA1, MB3_STRING, false, 0, 0},
    {15, 6, ZA1, MB3_INTEGER, false, 0, 100}, /* why the controller started */
};
static bool here(const property_spec_t *spec) { return spec->models & ON(purifier_id); }

static const property_spec_t *find(uint16_t s, uint16_t i) {
  for (size_t n = 0; n < sizeof(specs) / sizeof(specs[0]); ++n)
    if (here(&specs[n]) && specs[n].siid == s && specs[n].piid == i)
      return &specs[n];
  return NULL;
}

/* PM2.5 of the 3H (3:6): the stock spec's range is 0-600, and so is everything the ESP32 tells
 * Xiaomi's clients (miot_map_get). This project's MCU, armed on service 91, reports up to
 * PURIFIER_PM_MAX (1000 in its image), which Matter publishes. The other controllers use a fixed
 * range before and after the service 91 probe. Called with the MIIO lock held. */
static bool wide_pm(void) {
#if defined(CONFIG_MCU_MIIO_EXT) || defined(MIOT_EXT_HOST_TEST)
  return !PURIFIER_COMPANION && miot_ext_state() == MIOT_EXT_ARMED;
#else
  return false;
#endif
}
#define STOCK_PM_MAX 600

static double spec_max(const property_spec_t *spec, bool wide) {
  if (!PURIFIER_COMPANION && wide && spec->siid == 3 && spec->piid == 6 &&
      PURIFIER_PM_MAX > spec->max)
    return PURIFIER_PM_MAX;
  return spec->max;
}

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
  /* The extension module separately validates its negotiated payloads. */
  if (PURIFIER_COMPANION && !spec)
    return p->siid == 91;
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
  if (PURIFIER_MODERN) {
    if (count || siid != 9 || eiid < 1 || eiid > 5 || (PURIFIER_MEB1 && (eiid == 3 || eiid == 4)))
      return false;
  } else if (PURIFIER_COMPANION &&
             (count || !((siid == 8 && eiid == 1) || (siid == 9 && (eiid == 1 || eiid == 2)))))
    return false;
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

/* Always true on the 3H, which keeps the stock pass-through policy for unlisted addresses. */
static bool validate_request(void *context, miot_operation_t op, const miot_property_t *p) {
  (void)context;
  return miot_map_refusal(op, p) == 0;
}
/* 3H: 10:8 and 10:9 read back the measured rpm; a write sets the target, not the measurement. */
static bool set_is_value(void *context, const miot_property_t *property) {
  (void)context;
  return PURIFIER_COMPANION ||
         !(property->siid == 10 && (property->piid == 8 || property->piid == 9));
}

bool miot_map_init(void) {
  atomic_store(&core_readback_ok, false);
  atomic_store(&power_needs_readback, true);
  poll_phase = 0;
  const miot_callbacks_t callbacks = {.validate = validate,
                                      .validate_request = validate_request,
                                      .set_is_value = set_is_value,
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
  } else if (!PURIFIER_COMPANION && s == 3 && i == 6 && value->number > STOCK_PM_MAX) {
    value->number = STOCK_PM_MAX;
    snprintf(value->lexical, sizeof value->lexical, "%d", STOCK_PM_MAX);
  }
  value->reference_ms = reference_ms;
  return true;
}

#define SPECS (sizeof(specs) / sizeof(specs[0]))
size_t miot_map_property_count(void) {
  size_t count = 0;
  for (size_t n = 0; n < SPECS; ++n)
    count += here(&specs[n]);
  return count;
}
bool miot_map_property_at(size_t index, uint16_t *siid, uint16_t *piid, miot_mb3_value_t *value) {
  size_t n = 0;
  if (!siid || !piid || !value)
    return false;
  for (; n < SPECS; ++n)
    if (here(&specs[n]) && !index--)
      break;
  if (n == SPECS)
    return false;
  *siid = specs[n].siid;
  *piid = specs[n].piid;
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

/* A periodic read. An address the model does not have is left out. */
static bool read_batch(const miot_property_t *values, size_t count) {
  miot_property_t batch[8];
  size_t kept = 0;
  for (size_t i = 0; i < count && kept < sizeof(batch) / sizeof(batch[0]); ++i)
    if (values[i].siid)
      batch[kept++] = values[i];
  return miot_uart_request(MIOT_GET, batch, kept);
}
#define READ(values) read_batch(values, sizeof(values) / sizeof(values[0]))

bool miot_map_poll(void) {
  static bool target;
  bool queued;
  if (purifier_id == PURIFIER_ID_UNKNOWN)
    return true; /* nothing is asked of a controller whose dialect is not known */
  if (poll_phase == 5 && PURIFIER_COMPANION) {
    if (PURIFIER_ZA1) {
      const miot_property_t product[] = {
          {3, 1, ""}, {15, 13, ""}, {PURIFIER_FILTER_LIFE, ""}, {PURIFIER_FILTER_HOURS, ""}};
      queued = READ(product);
    } else if (PURIFIER_MEB1) {
      const miot_property_t product[] = {{2, 6, ""},
                                         {2, 7, ""},
                                         {3, 8, ""},
                                         {3, 9, ""},
                                         {PURIFIER_FILTER_LIFE, ""},
                                         {PURIFIER_FILTER_HOURS, ""}};
      queued = READ(product);
    } else {
      const uint8_t index = PURIFIER_VB4 ? 3 : 0;
      const miot_property_t product[] = {{2, 6, ""},
                                         {index, 8, ""},
                                         {index, 9, ""},
                                         {9, 9, ""},
                                         {PURIFIER_FILTER_LIFE, ""},
                                         {PURIFIER_FILTER_HOURS, ""},
                                         {PURIFIER_FILTER_DAYS, ""},
                                         {PURIFIER_VB4 ? 15 : 0, 1, ""}};
      queued = READ(product);
    }
    if (queued)
      poll_phase = 0;
    return queued;
  }
  if (poll_phase == 2 && !PURIFIER_COMPANION) {
    /* The batch is full: the target speed takes the place of the reset cause every other time. */
    const miot_property_t extra[] = {{PURIFIER_FILTER_LIFE, ""},
                                     {PURIFIER_FILTER_HOURS, ""},
                                     {PURIFIER_LOCK, ""},
                                     {PURIFIER_BRIGHTNESS, ""},
                                     {PURIFIER_RPM, ""},
                                     {PURIFIER_BUZZER, ""},
                                     {target ? 10 : 15, target ? 9 : 6, ""},
                                     {PURIFIER_DOOR, ""}};
    queued = READ(extra);
    target ^= queued;
  } else if (poll_phase == 2) {
    const miot_property_t extra[] = {
        {PURIFIER_LOCK, ""},  {PURIFIER_BRIGHTNESS, ""}, {PURIFIER_RPM, ""}, {PURIFIER_BUZZER, ""},
        {PURIFIER_UNITS, ""}, {PURIFIER_TARGET_RPM, ""}, {PURIFIER_DOOR, ""}};
    queued = READ(extra);
  } else {
    const miot_property_t core[] = {{PURIFIER_POWER, ""},    {PURIFIER_MODE, ""},
                                    {PURIFIER_FAVORITE, ""}, {PURIFIER_PM25, ""},
                                    {PURIFIER_HUMIDITY, ""}, {PURIFIER_TEMPERATURE, ""},
                                    {PURIFIER_FAULT, ""},    {PURIFIER_PRESET, ""}};
    queued = READ(core);
  }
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
  if (!PURIFIER_COMPANION)
    return 0;
  /* Match the companion controller's error codes, including per-item errors
   * in mixed batches. Service 91 has its own validator in the controller. */
  if (op == MIOT_ACTION) {
    if (PURIFIER_MODERN && (matches(value, 2, 1) || matches(value, 9, 1) || matches(value, 9, 2)))
      return 0;
    if (PURIFIER_FILTER_TAG && matches(value, 4, 1)) /* filter use back to 0 */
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
  return 0;
}
