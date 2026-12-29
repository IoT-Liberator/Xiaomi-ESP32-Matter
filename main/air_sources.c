#include "air_sources.h"
#include "air_session.h"
#include <stdlib.h>
#include <string.h>

typedef struct {
  uint32_t observed, lifetime;
  uint16_t sequence, value;
  uint8_t state;
} reading_t;

typedef struct {
  reading_t readings[AIR_CHANNELS];
  uint16_t id;
  char name[AIR_NAME];
  uint8_t length, channels, dirty, initial, fresh;
  bool rename, paired;
} source_t;

static source_t *sources[AIR_SLOTS];
static uint16_t revoked[AIR_SLOTS], last_id;
static unsigned cursor;
enum { PM_PAIR = (1u << AIR_PM25) | (1u << AIR_PM10), MAX_MS = 3600000 };

void air_unbind(uint8_t slot) {
  if (slot >= AIR_SLOTS || !sources[slot])
    return;
  if (sources[slot]->id)
    revoked[slot] = sources[slot]->id;
  free(sources[slot]);
  sources[slot] = NULL;
}

// Preserve sequence and observation time for every channel still authorized.
static void reregister(source_t *s, uint8_t channels) {
  s->id = 0;
  s->dirty = 0;
  for (unsigned i = 0; i < AIR_CHANNELS; ++i) {
    if (!(channels & (1u << i)))
      s->readings[i].state = 0;
    else if (s->readings[i].state)
      s->dirty |= 1u << i;
  }
  s->initial = s->dirty;
}

void air_bind(uint8_t slot, uint8_t channels, const char *name, size_t length) {
  if (slot >= AIR_SLOTS || !channels || channels > AIR_ALL_CHANNELS)
    return;
  if (!sources[slot])
    sources[slot] = calloc(1, sizeof(source_t));
  source_t *s = sources[slot];
  if (!s)
    return;
  // Drop only revoked paths. Retire the wire ID even if a path comes back
  // before the next poll, so the MCU cannot revive its previous value.
  if (s->channels & ~channels) {
    if (s->id)
      revoked[slot] = s->id;
    reregister(s, channels);
    s->fresh &= channels;
    if ((channels & PM_PAIR) != PM_PAIR)
      s->paired = false;
  }
  if (s->channels != channels)
    s->rename = true;
  s->channels = channels;
  char label[AIR_NAME];
  size_t n = air_name(label, name, length);
  if (s->length != n || memcmp(label, s->name, n)) {
    memcpy(s->name, label, n);
    s->length = n;
    s->rename = true;
  }
}

bool air_registered(uint8_t slot, uint16_t *id) {
  *id = slot < AIR_SLOTS && sources[slot] ? sources[slot]->id : 0;
  return *id != 0;
}

static bool accepts(const source_t *s, unsigned channel, uint32_t observed) {
  const reading_t *r = &s->readings[channel];
  return (s->channels & (1u << channel)) && (!r->state || (int32_t)(observed - r->observed) >= 0);
}

void air_report(uint8_t slot, uint8_t channel, air_state_t state, uint16_t value,
                uint32_t observed_ms, uint32_t lifetime_ms) {
  if (slot >= AIR_SLOTS || channel >= AIR_CHANNELS || !sources[slot] || !lifetime_ms ||
      lifetime_ms > MAX_MS || state < AIR_VALID || state > AIR_INVALID)
    return;
  source_t *s = sources[slot];
  uint8_t bit = 1u << channel;
  if (!accepts(s, channel, observed_ms))
    return;
  reading_t *r = &s->readings[channel];
  if (channel == AIR_HUMIDITY && value > 1000 && state == AIR_VALID)
    state = AIR_INVALID;
  r->observed = observed_ms;
  r->lifetime = lifetime_ms;
  r->value = value;
  r->state = state;
  if (bit & PM_PAIR)
    s->paired = false;
  s->dirty |= bit;
  s->fresh |= bit;
  if (!s->id)
    s->initial |= bit;
}

void air_pair(uint8_t slot, uint16_t pm25, uint16_t pm10, uint32_t observed_ms,
              uint32_t lifetime_ms) {
  if (slot >= AIR_SLOTS || !sources[slot] || !lifetime_ms || lifetime_ms > MAX_MS)
    return;
  source_t *s = sources[slot];
  if (!accepts(s, AIR_PM25, observed_ms) || !accepts(s, AIR_PM10, observed_ms))
    return;
  air_report(slot, AIR_PM25, AIR_VALID, pm25, observed_ms, lifetime_ms);
  air_report(slot, AIR_PM10, AIR_VALID, pm10, observed_ms, lifetime_ms);
  s->paired = true;
}

void air_sources_expire(uint32_t now) {
  for (unsigned i = 0; i < AIR_SLOTS; ++i) {
    source_t *s = sources[i];
    if (!s)
      continue;
    for (unsigned ch = 0; ch < AIR_CHANNELS; ++ch) {
      reading_t *r = &s->readings[ch];
      if (r->state && (int32_t)(now - r->observed) >= (int32_t)r->lifetime) {
        r->state = 0;
        s->dirty &= ~(1u << ch);
        s->initial &= s->dirty;
      }
    }
  }
}

void air_sources_reopen(void) {
  memset(revoked, 0, sizeof revoked);
  last_id = cursor = 0;
  for (unsigned i = 0; i < AIR_SLOTS; ++i) {
    source_t *s = sources[i];
    if (s)
      reregister(s, s->channels);
  }
}

bool air_sources_exhausted(void) { return last_id == UINT16_MAX; }
bool air_remove_next(air_packet_t *p) {
  for (unsigned i = 0; i < AIR_SLOTS; ++i) {
    if (revoked[i]) {
      air_command(p, AIR_CONTROL, AIR_REMOVE, revoked[i]);
      revoked[i] = 0;
      return true;
    }
  }
  return false;
}

bool air_register_next(air_packet_t *p) {
  for (unsigned i = 0; i < AIR_SLOTS; ++i) {
    source_t *s = sources[i];
    if (!s || (s->id && !s->rename))
      continue;
    if (!s->id)
      s->id = ++last_id;
    p->property = AIR_REGISTER;
    p->size = 8;
    air_put16(p, s->id);
    p->bytes[p->size++] = s->channels;
    memcpy(p->bytes + p->size, s->name, s->length);
    p->size += s->length;
    s->rename = false;
    return true;
  }
  return false;
}

bool air_initial_pending(void) {
  for (unsigned i = 0; i < AIR_SLOTS; ++i)
    if (sources[i] && sources[i]->initial)
      return true;
  return false;
}

// Advance only on dispatch of new observations. Skip intermediate reports overwritten
// in the queue. An independent update never borrows its neighbour's timestamp.
bool air_observe_next(air_packet_t *p, uint32_t now) {
  const unsigned count = AIR_CHANNELS * AIR_SLOTS;
  for (unsigned n = 0; n < count; ++n) {
    unsigned index = cursor;
    cursor = (cursor + 1) % count;
    source_t *s = sources[index / AIR_CHANNELS];
    unsigned channel = index % AIR_CHANNELS;
    uint8_t mask = 1u << channel;
    if (!s || !s->id || !(s->dirty & mask))
      continue;
    reading_t *r = &s->readings[channel];
    uint32_t age = now - r->observed;
    if (age >= r->lifetime)
      continue;
    // A rebuild sends the original sequence with less life, even across a lost ACK.
    uint16_t seq = r->sequence + !!(s->fresh & mask);
    if (s->paired && (mask & PM_PAIR)) {
      uint16_t a = s->readings[AIR_PM25].sequence, b = s->readings[AIR_PM10].sequence;
      uint16_t next = (s->fresh & mask) ? ((uint16_t)(a - b) < 32768 ? a + 1 : b + 1) : a;
      if ((uint16_t)(next - a) < 32768 && (uint16_t)(next - b) < 32768) {
        seq = next;
        mask = PM_PAIR;
      } else {
        s->paired = false;
      }
    }
    p->property = AIR_OBSERVE;
    p->size = 8;
    air_put16(p, s->id);
    air_put16(p, seq);
    air_put32(p, age);
    air_put32(p, r->lifetime - age);
    for (unsigned state = AIR_VALID; state <= AIR_INVALID; ++state)
      p->bytes[p->size++] = r->state == state ? mask : 0;
    for (unsigned ch = 0; ch < AIR_CHANNELS; ++ch) {
      if (!(mask & (1u << ch)))
        continue;
      s->readings[ch].sequence = seq;
      if (r->state == AIR_VALID)
        air_put16(p, s->readings[ch].value);
    }
    s->fresh &= ~mask;
    s->dirty &= ~mask;
    s->initial &= s->dirty;
    return true;
  }
  return false;
}
