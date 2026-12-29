#include "miot_protocol.h"
#ifdef MIOT_PRIVATE_AIR
#include "air_session.h"
#include "air_wire.h"
#endif
#ifndef MIOT_HOST_TEST
#include "esp_app_desc.h"
#endif

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Strict ASCII/JSON scalars, not a general JSON document parser. */
bool miot_scalar_valid(const char *s) {
  if (!s || !*s || strlen(s) > MIOT_VALUE_MAX)
    return false;
  if (!strcmp(s, "true") || !strcmp(s, "false"))
    return true;
  if (*s == '"') {
    ++s;
    while (*s && *s != '"') {
      if ((unsigned char)*s < 32 || (unsigned char)*s > 126)
        return false;
      if (*s++ == '\\') {
        char c = *s++;
        if (!c)
          return false;
        if (c == 'u') {
          for (int i = 0; i < 4; ++i) {
            if (!isxdigit((unsigned char)*s))
              return false;
            ++s;
          }
        } else if (!strchr("\"\\/bfnrt", c))
          return false;
      }
    }
    return *s == '"' && s[1] == 0;
  }
  const char *start = s;
  if (*s == '-')
    ++s;
  if (*s == '0')
    ++s;
  else {
    if (*s < '1' || *s > '9')
      return false;
    while (isdigit((unsigned char)*s))
      ++s;
  }
  if (*s == '.') {
    ++s;
    if (!isdigit((unsigned char)*s))
      return false;
    while (isdigit((unsigned char)*s))
      ++s;
  }
  if (*s == 'e' || *s == 'E') {
    ++s;
    if (*s == '+' || *s == '-')
      ++s;
    if (!isdigit((unsigned char)*s))
      return false;
    while (isdigit((unsigned char)*s))
      ++s;
  }
  if (*s)
    return false;
  errno = 0;
  double value = strtod(start, NULL);
  return errno != ERANGE && isfinite(value);
}

static bool integer(const char *s, int32_t *value) {
  if (!s || !*s)
    return false;
  const char *p = s;
  if (*p == '-')
    ++p;
  if (!*p)
    return false;
  while (*p)
    if (!isdigit((unsigned char)*p++))
      return false;
  errno = 0;
  char *end;
  long long v = strtoll(s, &end, 10);
  if (*end || errno || v < INT32_MIN || v > INT32_MAX)
    return false;
  *value = (int32_t)v;
  return true;
}

static bool identifier(const char *s, uint16_t *id) {
  int32_t value;
  if (!integer(s, &value) || value <= 0 || value > UINT16_MAX)
    return false;
  *id = (uint16_t)value;
  return true;
}

/* In-place tokenization preserves quotes/escapes in the token value. */
static int tokenize(char *line, char **args) {
  int count = 0;
  char *p = line;
  while (*p) {
    while (*p == ' ')
      ++p;
    if (!*p)
      break;
    if (count == 64)
      return -1;
    args[count++] = p;
    bool quoted = false, escaped = false;
    while (*p && (*p != ' ' || quoted)) {
      if (escaped)
        escaped = false;
      else if (*p == '\\' && quoted)
        escaped = true;
      else if (*p == '"')
        quoted = !quoted;
      ++p;
    }
    if (quoted || escaped)
      return -1;
    if (*p)
      *p++ = 0;
  }
  return count;
}

static bool emit(miot_protocol_t *p, const char *line) {
  char wire[MIOT_LINE_MAX + 1];
  size_t n = strlen(line);
  if (n > MIOT_LINE_MAX)
    return false;
  memcpy(wire, line, n);
  wire[n++] = '\r';
  if (p->callbacks.write && p->callbacks.write(p->callbacks.context, wire, n)) {
#ifdef MIOT_UART_STATS
    ++p->diagnostics.tx_lines;
#endif
    return true;
  }
  p->desynchronized = true;
  p->diagnostics.fault = MIOT_FAULT_TX;
  return false;
}

static void finish(miot_protocol_t *p, miot_outcome_t outcome, const int32_t *status) {
  p->active = false;
#ifdef MIOT_PRIVATE_AIR
  if (p->air_active) {
    p->air_active = false;
    air_timeout();
    return;
  }
#endif
#ifdef MIOT_UART_STATS
  ++p->diagnostics.completions;
  p->diagnostics.last_op = p->pending.operation;
  p->diagnostics.last_outcome = outcome;
  p->diagnostics.last_siid = p->pending.properties[0].siid;
  p->diagnostics.last_iid = p->pending.properties[0].piid;
#endif
  if (outcome == MIOT_EXPIRED)
    ++p->diagnostics.expired_requests;
  if (outcome == MIOT_REJECTED)
    ++p->diagnostics.rejected_requests;
  if (p->readback_required && (outcome == MIOT_DONE || outcome == MIOT_REJECTED) &&
      p->pending.operation == MIOT_GET && p->callbacks.recovery_ready &&
      p->callbacks.recovery_ready(p->callbacks.context, &p->pending, status)) {
    p->readback_required = false;
    ++p->diagnostics.recoveries;
  }
  if (p->callbacks.complete)
    p->callbacks.complete(p->callbacks.context, &p->pending, outcome, status);
}

/* Bytes the values of a request need in the queue; only SET keeps values. */
static size_t queued_text_size(const miot_request_t *r) {
  size_t size = 0;
  if (r->operation == MIOT_SET)
    for (size_t i = 0; i < r->count; ++i)
      size += strlen(r->properties[i].value) + 1;
  return size;
}

/* The caller has checked that queued_text_size() fits. */
static void pack(miot_queued_t *q, const miot_request_t *r) {
  char *text = q->text;
  q->operation = (uint8_t)r->operation;
  q->count = (uint8_t)r->count;
  q->created_ms = r->created_ms;
  q->completion_id = r->completion_id;
  for (size_t i = 0; i < r->count; ++i) {
    q->siid[i] = r->properties[i].siid;
    q->piid[i] = r->properties[i].piid;
    if (r->operation == MIOT_SET) {
      size_t size = strlen(r->properties[i].value) + 1;
      memcpy(text, r->properties[i].value, size);
      text += size;
    }
  }
}

static void unpack(miot_request_t *r, const miot_queued_t *q) {
  const char *text = q->text;
  memset(r, 0, sizeof(*r));
  r->operation = (miot_operation_t)q->operation;
  r->count = q->count;
  r->created_ms = q->created_ms;
  r->completion_id = q->completion_id;
  for (size_t i = 0; i < q->count; ++i) {
    r->properties[i].siid = q->siid[i];
    r->properties[i].piid = q->piid[i];
    if (q->operation == MIOT_SET) {
      size_t size = strlen(text) + 1;
      memcpy(r->properties[i].value, text, size);
      text += size;
    }
  }
}

/* Complete a queued request without replacing the active request or its callback payload. */
static void cancel_queue(miot_protocol_t *p, uint32_t now, bool all) {
  for (size_t i = 0; i < p->queue_count;) {
    if (!all && now - p->queue[i].created_ms < MIOT_RPC_MS) {
      ++i;
      continue;
    }
    miot_request_t completed;
    unpack(&completed, &p->queue[i]);
    if (!all)
      ++p->diagnostics.expired_requests;
    --p->queue_count;
    memmove(&p->queue[i], &p->queue[i + 1], (p->queue_count - i) * sizeof(p->queue[0]));
    if (p->callbacks.complete)
      p->callbacks.complete(p->callbacks.context, &completed, all ? MIOT_CANCELLED : MIOT_EXPIRED,
                            NULL);
  }
}

static void fault(miot_protocol_t *p) {
  p->desynchronized = true;
  if (p->active)
    finish(p, MIOT_IO_ERROR, NULL);
  cancel_queue(p, 0, true);
}

static int cache_index(const miot_protocol_t *p, uint16_t s, uint16_t i) {
  for (size_t n = 0; n < p->cache_count; ++n)
    if (p->cache[n].property.siid == s && p->cache[n].property.piid == i)
      return (int)n;
  return -1;
}

const miot_cache_entry_t *miot_protocol_cached(const miot_protocol_t *p, uint16_t s, uint16_t i) {
  int index = cache_index(p, s, i);
  return index < 0 ? NULL : &p->cache[index];
}

/* A well-formed value the map does not accept (out of its range, as a 10:8 of 36135): the
 * element is dropped and counted, the rest of the line stands (stock takes what the MCU says;
 * one odd value must not refuse a whole read or report). */
static bool refused(miot_protocol_t *p, const miot_property_t *v) {
  if (!p->callbacks.validate || p->callbacks.validate(p->callbacks.context, v))
    return false;
  ++p->diagnostics.refused_values;
  return true;
}

static bool validate_batch(miot_protocol_t *p, const miot_property_t *values, size_t n) {
  size_t new_count = 0;
  for (size_t i = 0; i < n; ++i) {
    if (!miot_scalar_valid(values[i].value))
      return false;
    if (p->callbacks.validate && !p->callbacks.validate(p->callbacks.context, &values[i]))
      return false;
    for (size_t j = 0; j < i; ++j)
      if (values[i].siid == values[j].siid && values[i].piid == values[j].piid)
        return false;
    if (cache_index(p, values[i].siid, values[i].piid) < 0)
      ++new_count;
  }
  return new_count + p->cache_count <= MIOT_CACHE_MAX;
}

static void publish(miot_protocol_t *p, const miot_property_t *values, size_t n, uint32_t now) {
  for (size_t i = 0; i < n; ++i) {
    int index = cache_index(p, values[i].siid, values[i].piid);
    if (index < 0)
      index = (int)p->cache_count++;
    p->cache[index].property = values[i];
    p->cache[index].updated_ms = now;
    if (p->callbacks.property)
      p->callbacks.property(p->callbacks.context, &values[i]);
  }
}

static bool property_tokens(miot_property_t *v, char *s, char *i, const char *value) {
  if (!identifier(s, &v->siid) || !identifier(i, &v->piid) || !miot_scalar_valid(value))
    return false;
  strcpy(v->value, value);
  return true;
}

static void remove_head(miot_protocol_t *p) {
  --p->queue_count;
  memmove(p->queue, p->queue + 1, p->queue_count * sizeof(p->queue[0]));
}

static bool encode(const miot_request_t *r, char *out, size_t size) {
  const char *verb = r->operation == MIOT_GET   ? "get_properties"
                     : r->operation == MIOT_SET ? "set_properties"
                                                : "action";
  int used = snprintf(out, size, "down %s", verb);
  for (size_t i = 0; i < r->count; ++i) {
    if (used < 0 || (size_t)used >= size)
      return false;
    int n = snprintf(out + used, size - (size_t)used, " %u %u%s%s", r->properties[i].siid,
                     r->properties[i].piid, r->operation == MIOT_SET ? " " : "",
                     r->operation == MIOT_SET ? r->properties[i].value : "");
    if (n < 0)
      return false;
    used += n;
  }
  return used >= 0 && (size_t)used < size;
}

bool miot_protocol_enqueue(miot_protocol_t *p, miot_operation_t op, const miot_property_t *values,
                           size_t count, uint32_t now) {
  return miot_protocol_enqueue_tracked(p, op, values, count, now, 0);
}

static bool enqueue_request(miot_protocol_t *p, miot_operation_t op, const miot_property_t *values,
                            size_t count, uint32_t now, uint32_t completion_id, bool internal) {
  if (p->desynchronized || (p->readback_required && op != MIOT_GET) || !values || count == 0 ||
      count > MIOT_BATCH_MAX || (op < MIOT_GET || op > MIOT_ACTION) ||
      (op == MIOT_ACTION && count != 1))
    return false;
  for (size_t i = 0; i < count; ++i) {
#if !defined(MIOT_PRODUCT_MJSTG1) || !MIOT_PRODUCT_MJSTG1
    if (miot_private_air(&values[i]))
      return false;
#endif
    if (!values[i].siid || !values[i].piid)
      return false;
    if (op == MIOT_SET && (!memchr(values[i].value, 0, sizeof(values[i].value)) ||
                           !miot_scalar_valid(values[i].value)))
      return false;
    if (!internal && p->callbacks.validate_request &&
        !p->callbacks.validate_request(p->callbacks.context, op, &values[i]))
      return false;
    for (size_t j = 0; j < i; ++j)
      if (values[i].siid == values[j].siid && values[i].piid == values[j].piid)
        return false;
  }
  miot_request_t r = {
      .operation = op, .count = count, .created_ms = now, .completion_id = completion_id};
  memcpy(r.properties, values, count * sizeof(*values));
  char wire[MIOT_LINE_MAX + 1];
  /* A request that fits one wire line also fits a queue entry; the second test only guards it. */
  if (!encode(&r, wire, sizeof(wire)) || queued_text_size(&r) > MIOT_QUEUE_TEXT_MAX)
    return false;
  /* Only adjacent updates to one property are interchangeable. Preserve cross-property order. */
  if (!completion_id && op == MIOT_SET && count == 1 && p->queue_count) {
    miot_queued_t *old = &p->queue[p->queue_count - 1];
    if (!old->completion_id && old->operation == MIOT_SET && old->count == 1 &&
        old->siid[0] == values[0].siid && old->piid[0] == values[0].piid) {
      pack(old, &r);
      return true;
    }
  }
  if (p->queue_count == MIOT_QUEUE_MAX)
    return false;
  pack(&p->queue[p->queue_count++], &r);
  return true;
}

bool miot_protocol_enqueue_tracked(miot_protocol_t *p, miot_operation_t op,
                                   const miot_property_t *values, size_t count, uint32_t now,
                                   uint32_t completion_id) {
  return enqueue_request(p, op, values, count, now, completion_id, false);
}

bool miot_protocol_enqueue_internal(miot_protocol_t *p, miot_operation_t op,
                                    const miot_property_t *values, size_t count, uint32_t now,
                                    uint32_t completion_id) {
  return enqueue_request(p, op, values, count, now, completion_id, true);
}

bool miot_protocol_set_pending(const miot_protocol_t *p, uint16_t siid, uint16_t piid) {
  if (p->active && p->pending.operation == MIOT_SET)
    for (size_t i = 0; i < p->pending.count; ++i)
      if (p->pending.properties[i].siid == siid && p->pending.properties[i].piid == piid)
        return true;
  for (size_t q = 0; q < p->queue_count; ++q)
    if (p->queue[q].operation == MIOT_SET)
      for (size_t i = 0; i < p->queue[q].count; ++i)
        if (p->queue[q].siid[i] == siid && p->queue[q].piid[i] == piid)
          return true;
  return false;
}

void miot_protocol_tick(miot_protocol_t *p, uint32_t now) {
  if (p->rx_length && now - p->last_rx_ms >= 1000) {
    p->rx_length = 0;
    p->discard = true; /* A tail of the expired line must never become a command. */
  }
#ifdef MIOT_PRIVATE_AIR
  if (p->air_active && now - p->pending.created_ms >= MIOT_RPC_MS)
    finish(p, MIOT_EXPIRED, NULL); // 91:58 resolves ambiguity without a generic readback.
#endif
  if (p->active && now - p->pending.created_ms >= MIOT_RPC_MS) {
    if (p->pending.operation == MIOT_GET && !p->desynchronized) {
      /* A read changes nothing on the MCU, so an unanswered one is not ambiguous: it is
       * abandoned, unsent work is dropped and the core is read again before any write, as after
       * an RX loss. Only a SET or ACTION latches. A late answer to it is checked against the
       * request then pending like any other, and only an identical read can match it. */
      ++p->diagnostics.abandoned_reads;
      finish(p, MIOT_EXPIRED, NULL);
      cancel_queue(p, now, true);
      p->readback_required = true;
      p->diagnostics.readback_seen = false;
      if (p->callbacks.session_reset)
        p->callbacks.session_reset(p->callbacks.context);
    } else if (!p->desynchronized) {
      /* A SET or ACTION expires as the stock module lets it:
       * the link is released, nothing is retried and nothing restarts. Its outcome is unknown:
       * a setting is read again, an action is reported expired. Its operation and ids are held
       * off the line for one more budget, and a late answer meanwhile is dropped. */
      ++p->diagnostics.expired_writes;
      pack(&p->expired, &p->pending);
      p->quarantine = true;
      p->quarantine_until = now + MIOT_QUARANTINE_MS;
      finish(p, MIOT_EXPIRED, NULL);
      /* The request is done with: its own slot carries the ids of the read (no copy on the
       * UART task's stack). */
      if (p->pending.operation == MIOT_SET) {
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
        /* Direction (8.1) is write-only. Reuse the product validator and
         * compact the readable subset in place after saving the expiry. */
        size_t readable = 0;
        for (size_t i = 0; i < p->pending.count; ++i) {
          miot_property_t *v = &p->pending.properties[i];
          v->value[0] = 0;
          if (!p->callbacks.validate_request ||
              p->callbacks.validate_request(p->callbacks.context, MIOT_GET, v)) {
            if (readable != i)
              p->pending.properties[readable] = *v;
            ++readable;
          }
        }
        if (readable) {
          /* A full queue can include requests expiring with this SET. Keep
           * live work in order, even when it leaves no room for readback. */
          if (p->queue_count == MIOT_QUEUE_MAX)
            cancel_queue(p, now, false);
          (void)enqueue_request(p, MIOT_GET, p->pending.properties, readable, now, 0, true);
        }
#else
        for (size_t i = 0; i < p->pending.count; ++i)
          p->pending.properties[i].value[0] = 0;
        (void)enqueue_request(p, MIOT_GET, p->pending.properties, p->pending.count, now, 0, true);
#endif
      }
    } else {
      finish(p, MIOT_EXPIRED, NULL);
    }
  }
  if (p->quarantine && (int32_t)(now - p->quarantine_until) >= 0)
    p->quarantine = false;
  if (p->desynchronized)
    fault(p);
  else
    cancel_queue(p, now, false);
  if (p->heartbeat_enabled && !p->desynchronized && now - p->heartbeat_ms >= MIOT_HEARTBEAT_MS) {
    miot_property_t hb = {.siid = 13, .piid = 9, .value = "60"};
    if (enqueue_request(p, MIOT_SET, &hb, 1, now, 0, true))
      p->heartbeat_ms = now;
  }
}

/* An id of the expired request (siid and piid, or siid and aiid). */
static bool expired_id(const miot_protocol_t *p, uint16_t siid, uint16_t id) {
  for (size_t k = 0; k < p->expired.count; ++k)
    if (p->expired.siid[k] == siid && p->expired.piid[k] == id)
      return true;
  return false;
}

/* The queue's head touches an id of the expired request: it waits for the quarantine's end, so
 * that nothing on the line could match a late answer to it. The rest of the queue keeps its
 * order behind the head. */
static bool held(const miot_protocol_t *p, uint32_t now) {
  if (!p->quarantine || (int32_t)(now - p->quarantine_until) >= 0 || !p->queue_count)
    return false;
  for (size_t i = 0; i < p->queue[0].count; ++i)
    if (expired_id(p, p->queue[0].siid[i], p->queue[0].piid[i]))
      return true;
  return false;
}

static bool poll(miot_protocol_t *p, uint32_t now) {
#if defined(MIOT_UART_STATS) || (defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1)
  ++p->diagnostics.polls;
#endif
  p->diagnostics.peer_starting = false;
#if PURIFIER_UNIFIED
  /* Nothing else is said to a controller of an unknown model. It answers with its `model` line,
   * as after its own start; asked again at every eighth poll. */
  if (purifier_id == PURIFIER_ID_UNKNOWN)
    return emit(p, p->model_polls++ % 8 ? "down none" : "down MIIO_model_req");
#endif
  if (p->desynchronized || p->active)
    return emit(p, "error");
  bool ready = !p->sent_any || now - p->last_send_ms >= 500;
#ifdef MIOT_PRIVATE_AIR
  // Alternate under contention. Give a queued control its normal turn first.
  if (ready && (!p->queue_count || p->air_turn) && !p->readback_required && !p->network_dirty &&
      p->callbacks.allow_air && p->callbacks.allow_air()) {
    char line[AIR_LINE];
    if (air_next(now, line, sizeof line)) {
      p->pending.count = 0;
      p->pending.created_ms = p->last_send_ms = now;
      p->air_active = p->active = p->sent_any = true;
      p->air_turn = false;
      if (!emit(p, line)) {
        fault(p);
        return false;
      }
      return true;
    }
  }
#endif
  if (p->queue_count && !held(p, now) && ready) {
#ifdef MIOT_PRIVATE_AIR
    p->air_turn = true;
#endif
    unpack(&p->pending, &p->queue[0]);
    remove_head(p);
    char line[MIOT_LINE_MAX + 1];
    p->active = true;
    if (!encode(&p->pending, line, sizeof(line)) || !emit(p, line)) {
      fault(p);
      return false;
    }
    p->pending.sent = true;
    p->sent_any = true;
    p->last_send_ms = now;
    return true;
  }
  if (p->network_dirty) {
    char line[40];
    snprintf(line, sizeof(line), "down MIIO_net_change %s %d", p->network, p->progress);
    if (p->progress < 0) /* no step: the state alone */
      *strrchr(line, ' ') = '\0';
    if (!emit(p, line))
      return false;
    p->network_dirty = false;
    return true;
  }
  if (MIOT_REQUEST_MCU_VERSION && !p->mcu_version[0] && !p->version_asked) {
    p->version_asked = true;
    return emit(p, "down MIIO_mcu_version_req");
  }
  return emit(p, "down none");
}

static bool result(miot_protocol_t *p, char **a, int n, uint32_t now) {
  uint16_t late_s, late_i;
  if (p->quarantine && n >= 3 && identifier(a[1], &late_s) && identifier(a[2], &late_i) &&
      expired_id(p, late_s, late_i))
    ++p->diagnostics.late_results; /* nothing on the line has its ids: it matches nothing */
  if (!p->active || p->desynchronized)
    return false;
  miot_property_t values[MIOT_REPORT_MAX] = {0};
  size_t value_count = 0;
  int32_t status[MIOT_BATCH_MAX] = {0};
  bool matched[MIOT_BATCH_MAX] = {0};
  bool rejected = false;
  if (p->pending.operation == MIOT_ACTION) {
    uint16_t s, i;
    if (n < 4 || n % 2 != 0 || !identifier(a[1], &s) || !identifier(a[2], &i) ||
        !integer(a[3], &status[0]) || s != p->pending.properties[0].siid ||
        i != p->pending.properties[0].piid || (n - 4) / 2 > MIOT_REPORT_MAX)
      return false;
    if (status[0] && n != 4)
      return false;
    for (int j = 4; j < n; j += 2) {
      miot_property_t *v = &values[value_count++];
      v->siid = s;
      if (!identifier(a[j], &v->piid) || !miot_scalar_valid(a[j + 1]))
        return false;
      strcpy(v->value, a[j + 1]);
    }
    rejected = status[0] != 0;
  } else {
    size_t total = 0;
    for (int j = 1; j < n;) {
      uint16_t s, i;
      int32_t code;
      if (j + 2 >= n || !identifier(a[j], &s) || !identifier(a[j + 1], &i) ||
          !integer(a[j + 2], &code))
        return false;
      j += 3;
      size_t k;
      for (k = 0; k < p->pending.count; ++k)
        if (p->pending.properties[k].siid == s && p->pending.properties[k].piid == i)
          break;
      if (k == p->pending.count || matched[k])
        return false;
      matched[k] = true;
      status[k] = code;
      rejected |= code != 0;
      ++total;
      if (p->pending.operation == MIOT_GET && code == 0) {
        if (j == n || !property_tokens(&values[value_count], a[j - 3], a[j - 2], a[j]))
          return false;
        ++j;
        if (refused(p, &values[value_count])) {
          status[k] = MIOT_VALUE_REFUSED; /* this element only: MIIO LAN answers it so */
          rejected = true;
        } else
          ++value_count;
      }
    }
    if (total != p->pending.count)
      return false;
  }
  if (!validate_batch(p, values, value_count))
    return false;
  publish(p, values, value_count, now);
  /* A write the MCU took is its new value at once: Matter and the LAN read it from the cache now,
   * not after the next poll, which still reads what the MCU made of it. Only a property already
   * read, with a value the map takes; no report goes up for it (the writer knows). */
  if (p->pending.operation == MIOT_SET)
    for (size_t k = 0; k < p->pending.count; ++k) {
      const miot_property_t *v = &p->pending.properties[k];
      int index = cache_index(p, v->siid, v->piid);
      if (status[k] == 0 && index >= 0 && miot_scalar_valid(v->value) &&
          (!p->callbacks.validate || p->callbacks.validate(p->callbacks.context, v)) &&
          (!p->callbacks.set_is_value || p->callbacks.set_is_value(p->callbacks.context, v))) {
        p->cache[index].property = *v;
        p->cache[index].updated_ms = now;
      }
    }
  if (!emit(p, "ok")) {
    fault(p);
    return true;
  }
  if (!rejected && p->pending.operation == MIOT_GET) {
    p->diagnostics.last_readback_ms = now;
    p->diagnostics.readback_seen = true;
  }
  finish(p, rejected ? MIOT_REJECTED : MIOT_DONE, status);
  return true;
}

static bool identity_model(const char *s) {
  size_t n = strlen(s);
  if (n == 0 || n > 23)
    return false;
  int dots = 0;
  for (size_t i = 0; i < n; ++i) {
    if (s[i] == '.') {
      if (i == 0 || i == n - 1 || s[i - 1] == '.')
        return false;
      ++dots;
    } else if (!isalnum((unsigned char)s[i]) && s[i] != '_' && s[i] != '-')
      return false;
  }
  return dots == 2;
}

static bool dispatch(miot_protocol_t *p, char **a, int n, uint32_t now) {
#ifdef PURIFIER_MODERN /* not the robot */
  /* The Elite handshake starts by requesting the non-echoing UART mode
   * which this transport already uses. */
  if (PURIFIER_MEB1 && n == 2 && !strcmp(a[0], "echo") && !strcmp(a[1], "off"))
    return emit(p, "ok");
  /* The original Elite, 4 and 4 Pro firmware repeats this line at start until it reads ok, and
   * asks for a reboot otherwise. This application never updates the controller by itself. */
  /* The Elite found a file it received wrong. The original repeats this until it is answered. */
  if (PURIFIER_MEB1 && n == 2 && !strcmp(a[0], "mcu_boot") && !strcmp(a[1], "fail")) {
    ++p->diagnostics.update_refused;
    return emit(p, "ok");
  }
  if (PURIFIER_MODERN && n == 2 && !strcmp(a[0], "set_mcu_auto_ota") &&
      (!strcmp(a[1], "on") || !strcmp(a[1], "off")))
    return emit(p, "ok");
#endif
  if (!strcmp(a[0], "get_down"))
    return n == 1 && poll(p, now);
#ifdef MIOT_PRIVATE_AIR
  if (p->air_active && !strcmp(a[0], "result"))
    return false; // Only the exact private result path below may consume it.
#endif
  if (!strcmp(a[0], "result"))
    return result(p, a, n, now);
  if (!strcmp(a[0], "properties_changed")) {
    if (n < 4 || (n - 1) % 3 || (n - 1) / 3 > MIOT_REPORT_MAX)
      return false;
    miot_property_t v[MIOT_REPORT_MAX];
    size_t count = (size_t)(n - 1) / 3;
    size_t kept = 0;
    for (size_t i = 0; i < count; ++i) {
      if (!property_tokens(&v[kept], a[1 + 3 * i], a[2 + 3 * i], a[3 + 3 * i]))
        return false;
      if (!refused(p, &v[kept]))
        ++kept;
    }
    count = kept;
    if (!validate_batch(p, v, count))
      return false;
    publish(p, v, count, now);
#ifdef MIOT_UART_STATS
    if (count)
      ++p->diagnostics.reports;
#endif
    return emit(p, "ok");
  }
  if (!strcmp(a[0], "event_occured")) {
    uint16_t s, e;
    if (n < 3 || n % 2 != 1 || (n - 3) / 2 > MIOT_REPORT_MAX || !identifier(a[1], &s) ||
        !identifier(a[2], &e) || !p->callbacks.event)
      return false;
    miot_property_t v[MIOT_REPORT_MAX] = {0};
    size_t count = (size_t)(n - 3) / 2;
    for (size_t i = 0; i < count; ++i) {
      v[i].siid = s;
      if (!identifier(a[3 + 2 * i], &v[i].piid) || !miot_scalar_valid(a[4 + 2 * i]))
        return false;
      strcpy(v[i].value, a[4 + 2 * i]);
      for (size_t j = 0; j < i; ++j)
        if (v[j].piid == v[i].piid)
          return false;
    }
    bool accepted = p->callbacks.event(p->callbacks.context, s, e, v, count);
#ifdef MIOT_UART_STATS
    if (accepted)
      ++p->diagnostics.events;
#endif
    return emit(p, accepted ? "ok" : "error");
  }
  if (!strcmp(a[0], "model")) {
    if (n == 1)
      return emit(p, p->model);
    if (n != 2 || !identity_model(a[1]))
      return false;
#if PURIFIER_UNIFIED
    purifier_announced(purifier_id_of(a[1]));
#endif
    if (strcmp(a[1], MIOT_PRODUCT_MODEL))
      return false;
    strcpy(p->model, a[1]);
    p->diagnostics.peer_starting = true;
    if (!emit(p, "ok"))
      return false;
    if (p->callbacks.identity)
      p->callbacks.identity(p->callbacks.context);
    return true;
  }
  if (!strcmp(a[0], "mcu_version")) {
    if (n != 2 || strlen(a[1]) != 4)
      return false;
    for (int i = 0; i < 4; ++i)
      if (!isdigit((unsigned char)a[1][i]))
        return false;
    strcpy(p->mcu_version, a[1]);
    p->diagnostics.peer_starting = true; /* part of the identity after a restart */
    return emit(p, "ok");
  }
  if (!strcmp(a[0], "ble_config")) {
    if (n == 2 && !strcmp(a[1], "dump")) {
      char line[80];
      /* Hardcoded 0.1.0 and bracketed spelling await confirmation against a stock
       * UART capture. Preserve these compatibility bytes until then. */
      snprintf(line, sizeof(line), "[\"product id\":%u,\"version\":0.1.0_%04u]", p->ble_product,
               p->ble_version);
      return emit(p, line);
    }
    int32_t product, version = p->ble_version;
    if ((n != 3 && n != 4) || strcmp(a[1], "set") || !integer(a[2], &product) || product < 0 ||
        product > 65535 ||
        (n == 4 &&
         (strlen(a[3]) != 4 || !integer(a[3], &version) || version < 0 || version > 9999)))
      return false;
    if (n == 4) {
      for (int i = 0; i < 4; ++i)
        if (!isdigit((unsigned char)a[3][i]))
          return false;
    }
    p->ble_product = (uint16_t)product;
    p->ble_version = (uint16_t)version;
    p->diagnostics.peer_starting = true; /* part of the identity after a restart */
    return emit(p, "ok");
  }
  if (!strcmp(a[0], "time")) {
    if (n != 1 && !(n == 2 && !strcmp(a[1], "posix")))
      return false;
    char reply[64] = {0};
    if (!p->callbacks.time ||
        !p->callbacks.time(p->callbacks.context, n == 2, reply, sizeof(reply)))
      return emit(p, "0");
    if (!memchr(reply, 0, sizeof(reply)) || !*reply || strpbrk(reply, "\r\n"))
      return false;
    return emit(p, reply);
  }
  if (!strcmp(a[0], "error")) {
#ifdef MIOT_PRIVATE_AIR
    if (p->air_active) {
      finish(p, MIOT_REJECTED, NULL);
      return emit(p, "ok");
    }
#endif
    /* No wire request ID: an unstructured error cannot safely identify a newer operation. */
    if (!p->active)
      return false;
    p->diagnostics.fault = MIOT_FAULT_REMOTE;
    fault(p);
    return emit(p, "error");
  }
  if (!strcmp(a[0], "reboot") || !strcmp(a[0], "restore")) {
    /* `restore` is what the stock MCU sends for the both-buttons gestures: a factory reset of
     * this firmware (docs/LIFECYCLE_RECOVERY.md). Same handshake and admission as `reboot`. */
    miot_lifecycle_action_t action =
        !strcmp(a[0], "restore") ? MIOT_LIFE_FACTORY_RESET : MIOT_LIFE_REBOOT;
    if (n != 1 || !p->callbacks.lifecycle ||
        !p->callbacks.lifecycle(p->callbacks.context, action, MIOT_LIFE_RESERVE)) {
      ++p->denied_lifecycle;
      return false;
    }
    bool acked = emit(p, "ok");
    (void)p->callbacks.lifecycle(p->callbacks.context, action,
                                 acked ? MIOT_LIFE_COMMIT : MIOT_LIFE_CANCEL);
    return acked;
  }
  if (!strcmp(a[0], "factory") || !strcmp(a[0], "update_me")) {
    ++p->denied_lifecycle;
    return false; // Manufacturing and unqualified MCU update are not Matter factory reset.
  }
  /* `mlink <major> <minor>` of an older MCU build is an unknown verb: `error`, no desync, and that
   * MCU stays on MIIO (docs/MIIO_EXTENSIONS.md section 2). */
  if (n != 1)
    return false;
  if (!strcmp(a[0], "net"))
    return emit(p, p->network);
  if (!strcmp(a[0], "mac"))
    return emit(p, p->mac);
  if (!strcmp(a[0], "arch"))
    return emit(p, "esp32");
  if (!strcmp(a[0], "version")) {
#ifdef MIOT_HOST_TEST
    return emit(p, "host-test");
#else
    return emit(p, esp_app_get_description()->version);
#endif
  }
  return false;
}

size_t miot_protocol_feed(miot_protocol_t *p, const uint8_t *bytes, size_t length, uint32_t now) {
  miot_protocol_tick(p, now);
  for (size_t i = 0; i < length; ++i) {
    uint8_t c = bytes[i];
    p->last_rx_ms = now;
    if (c == '\r') {
#ifdef MIOT_UART_STATS
      ++p->diagnostics.rx_lines;
#endif
      if (p->discard) {
        p->discard = false;
        ++p->malformed_lines;
        emit(p, "error");
      } else {
        p->rx[p->rx_length] = 0;
#ifdef MIOT_PRIVATE_AIR
        if (p->air_active && !strncmp(p->rx, "result ", 7) && air_result(p->rx)) {
          p->active = p->air_active = false;
          if (!emit(p, "ok"))
            fault(p);
          p->rx_length = 0;
          continue;
        }
#endif
        char *args[64];
        int n = tokenize(p->rx, args);
        if (n < 1 || !dispatch(p, args, n, now)) {
          ++p->malformed_lines;
          emit(p, "error");
        }
      }
      p->rx_length = 0;
    } else if (p->discard)
      continue;
    else if (c == 8 || c == 127) {
      if (p->rx_length)
        --p->rx_length;
    } else if (c == '\n')
      continue;
    else if (c < 32 || c > 126) {
      p->discard = true;
      p->rx_length = 0;
    } else if (p->rx_length == MIOT_LINE_MAX) {
      p->discard = true;
      p->rx_length = 0;
    } else if (c != ' ' || p->rx_length != 0)
      p->rx[p->rx_length++] = (char)c;
  }
  return length;
}

bool miot_protocol_network_token(const char *state) {
  static const char *const states[] = {"unprov", "uap", "offline", "local", "cloud", "updating"};
  if (!state)
    return false;
  for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); ++i)
    if (!strcmp(state, states[i]))
      return true;
  return false;
}

static void set_network(miot_protocol_t *p, const char *state, int progress) {
  if (strcmp(state, p->network) || p->progress != progress) {
    strcpy(p->network, state);
    p->progress = (int8_t)progress;
    p->network_dirty = true;
  }
}

bool miot_protocol_network(miot_protocol_t *p, const char *state) {
  if (!miot_protocol_network_token(state))
    return false;
  set_network(p, state, -1);
  return true;
}

bool miot_protocol_progress(miot_protocol_t *p, int progress) {
  if (progress < -1 || progress > 100)
    return false;
  set_network(p, "updating", progress);
  return true;
}

void miot_protocol_heartbeat(miot_protocol_t *p, bool enabled, uint32_t now) {
  p->heartbeat_enabled = enabled;
  p->heartbeat_ms = now;
}

void miot_protocol_init(miot_protocol_t *p, const miot_callbacks_t *callbacks, const char *mac,
                        uint32_t now) {
  memset(p, 0, sizeof(*p));
  if (callbacks)
    p->callbacks = *callbacks;
  strcpy(p->network, "unprov");
  p->progress = -1;
  strcpy(p->model, MIOT_PRODUCT_MODEL);
  if (mac && strlen(mac) == 12) {
    bool valid = true;
    for (int i = 0; i < 12; ++i)
      if (!isxdigit((unsigned char)mac[i]))
        valid = false;
    if (valid)
      for (int i = 0; i < 12; ++i)
        p->mac[i] = (char)tolower((unsigned char)mac[i]);
  }
  if (!*p->mac)
    strcpy(p->mac, "000000000000");
  p->heartbeat_ms = now;
}

void miot_protocol_rx_loss(miot_protocol_t *p, uint32_t now) {
  ++p->diagnostics.rx_errors;
  if (p->desynchronized) {
    fault(p);
  } else {
    /* A request on the line stays pending: its answer may still arrive whole, or it expires as an
     * unanswered one does (miot_protocol_tick: a read is abandoned, a write is quarantined and
     * read again). Lost bytes alone never latch the link. */
    cancel_queue(p, now, true);
    p->cache_count = 0;
    p->readback_required = true;
    p->diagnostics.readback_seen = false;
    if (p->callbacks.session_reset)
      p->callbacks.session_reset(p->callbacks.context);
  }
  p->rx_length = 0;
  p->discard = true;
}
void miot_protocol_peer_reset(miot_protocol_t *p, uint32_t now) {
  if (p->active)
    finish(p, MIOT_CANCELLED, NULL);
  cancel_queue(p, now, true);
  p->cache_count = 0;
  p->rx_length = 0;
  p->discard = true;
  p->desynchronized = false;
  p->readback_required = true;
  p->diagnostics.fault = MIOT_FAULT_NONE;
  p->diagnostics.readback_seen = false;
  p->network_dirty = true;
  p->sent_any = false;
  if (p->callbacks.session_reset)
    p->callbacks.session_reset(p->callbacks.context);
}
void miot_protocol_diagnostics(const miot_protocol_t *p, miot_diagnostics_t *out) {
  *out = p->diagnostics;
  out->malformed_lines = p->malformed_lines;
  out->denied_lifecycle = p->denied_lifecycle;
  out->state = p->desynchronized ? 2 : p->readback_required ? 1 : 0;
  out->queue_depth = p->queue_count;
}
