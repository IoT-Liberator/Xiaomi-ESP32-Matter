#include "miot_map_3h.h"
#include "purifier_model.h"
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

static const property_spec_t *find(uint16_t s, uint16_t i) {
  for (size_t n = 0; n < sizeof(specs) / sizeof(specs[0]); ++n)
    if (specs[n].siid == s && specs[n].piid == i)
      return &specs[n];
  return NULL;
}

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
/* The core of the readback is power (2:2) and mode (2:5), both answered. A sensor the MCU cannot
 * read (an error code for PM2.5, temperature, humidity) does not make a working unit unhealthy;
 * it is reported as that property's error. */
static bool core_answered(const miot_request_t *r, const int32_t *status, bool *power) {
  bool mode = false;
  *power = false;
  if (!status || r->operation != MIOT_GET)
    return false;
  for (size_t i = 0; i < r->count; ++i) {
    *power |= r->properties[i].siid == 2 && r->properties[i].piid == 2 && status[i] == 0;
    mode |= r->properties[i].siid == 2 && r->properties[i].piid == 5 && status[i] == 0;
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
      if (request->properties[i].siid == 2 && request->properties[i].piid == 2)
        atomic_store(&power_needs_readback, true);
  }
  /* Either toggle may have changed the power state. */
  if (request->operation == MIOT_ACTION && request->properties[0].siid == 8)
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

/* 10:8 and 10:9 read back the measured rpm; a write sets the target, not the measurement. */
static bool set_is_value(void *context, const miot_property_t *property) {
  (void)context;
  return !(property->siid == 10 && (property->piid == 8 || property->piid == 9));
}

bool miot_map_init(void) {
  atomic_store(&core_readback_ok, false);
  atomic_store(&power_needs_readback, true);
  poll_phase = 0;
  /* The LAN's requests are not held to the curated table: the MCU answers each with its own
   * code (docs/MIIO_LAN.md, "Properties"). */
  const miot_callbacks_t callbacks = {.validate = validate,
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
  } else if (s == 3 && i == 6 && value->number > STOCK_PM_MAX) {
    value->number = STOCK_PM_MAX;
    snprintf(value->lexical, sizeof value->lexical, "%d", STOCK_PM_MAX);
  }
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

bool miot_map_apply_power(bool on) { return miot_map_set(2, 2, on ? "true" : "false"); }
bool miot_map_apply_mode(uint8_t mode) {
  char v[4];
  snprintf(v, sizeof(v), "%u", mode);
  return miot_map_set(2, 5, v);
}
bool miot_map_apply_favorite_level(uint8_t level) {
  if (level > 14)
    return false;
  miot_property_t p[2] = {{.siid = 2, .piid = 5, .value = "2"}, {.siid = 10, .piid = 10}};
  snprintf(p[1].value, sizeof(p[1].value), "%u", level);
  return miot_uart_request(MIOT_SET, p, 2);
}

bool miot_map_poll(void) {
  static const miot_property_t core[] = {{.siid = 2, .piid = 2},   {.siid = 2, .piid = 5},
                                         {.siid = 10, .piid = 10}, {.siid = 3, .piid = 6},
                                         {.siid = 3, .piid = 7},   {.siid = 3, .piid = 8},
                                         {.siid = 2, .piid = 1},   {.siid = 2, .piid = 4}};
  static const miot_property_t extra[] = {{.siid = 4, .piid = 3},  {.siid = 4, .piid = 5},
                                          {.siid = 7, .piid = 1},  {.siid = 6, .piid = 1},
                                          {.siid = 10, .piid = 8}, {.siid = 5, .piid = 1},
                                          {.siid = 15, .piid = 6}, {.siid = 15, .piid = 5}};
  bool extras = poll_phase == 2;
  bool queued =
      miot_uart_request(MIOT_GET, extras ? extra : core,
                        extras ? sizeof(extra) / sizeof(extra[0]) : sizeof(core) / sizeof(core[0]));
  if (queued)
    poll_phase = (poll_phase + 1) % 3;
  return queued;
}

int32_t miot_map_refusal(miot_operation_t op, const miot_property_t *value) {
  if (!value)
    return -4003;
  if (op == MIOT_SET &&
      (!memchr(value->value, 0, sizeof(value->value)) || !miot_scalar_valid(value->value)))
    return -4005;
  return 0;
}
