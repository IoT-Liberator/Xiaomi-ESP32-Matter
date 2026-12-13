#include "diag_journal.h"
#include <string.h>

#define DIAG_MAGIC 0x44494147u /* "DIAG" */

void diag_journal_start(diag_journal_t *j, bool power_on) {
  bool kept = !power_on && j->magic == DIAG_MAGIC && j->head < DIAG_EVENTS &&
              j->count <= DIAG_EVENTS && j->log_head < DIAG_LOG_BYTES &&
              j->log_used <= DIAG_LOG_BYTES;
  if (!kept) {
    memset(j, 0, sizeof(*j));
    j->magic = DIAG_MAGIC;
  }
  j->boots = (uint16_t)(j->boots + 1);
}

void diag_journal_add(diag_journal_t *j, uint32_t ms, diag_code_t code, uint32_t arg) {
  diag_event_t *e = &j->events[j->head];
  e->ms = ms;
  e->boot = j->boots;
  e->code = (uint8_t)code;
  e->reserved = 0;
  e->arg = arg;
  j->head = (uint16_t)((j->head + 1) % DIAG_EVENTS);
  if (j->count < DIAG_EVENTS)
    ++j->count;
}

/* Drops whole lines from the oldest end until `need` bytes are free. */
static void make_room(diag_journal_t *j, size_t need) {
  while (j->log_used && DIAG_LOG_BYTES - j->log_used < need) {
    size_t tail = (j->log_head + DIAG_LOG_BYTES - j->log_used) % DIAG_LOG_BYTES;
    while (j->log_used) {
      char c = j->log[tail];
      tail = (tail + 1) % DIAG_LOG_BYTES;
      --j->log_used;
      if (c == '\n')
        break;
    }
  }
}

void diag_journal_add_line(diag_journal_t *j, const char *line, size_t length) {
  while (length && (line[length - 1] == '\n' || line[length - 1] == '\r'))
    --length;
  if (length > 200)
    length = 200;
  make_room(j, length + 1);
  for (size_t i = 0; i <= length; ++i) {
    char c = i < length ? line[i] : '\n';
    if (i < length && (c == '\n' || (unsigned char)c < 0x20))
      c = ' ';
    j->log[j->log_head] = c;
    j->log_head = (uint16_t)((j->log_head + 1) % DIAG_LOG_BYTES);
  }
  j->log_used = (uint16_t)(j->log_used + length + 1);
}

size_t diag_journal_copy_events(const diag_journal_t *j, diag_event_t *out, size_t max) {
  size_t n = j->count < max ? j->count : max;
  size_t first = (j->head + DIAG_EVENTS - j->count) % DIAG_EVENTS;
  first = (first + (j->count - n)) % DIAG_EVENTS; /* the newest `n` */
  for (size_t i = 0; i < n; ++i)
    out[i] = j->events[(first + i) % DIAG_EVENTS];
  return n;
}

size_t diag_journal_copy_log(const diag_journal_t *j, size_t offset, char *out, size_t capacity) {
  if (!capacity)
    return 0;
  size_t n = 0;
  if (offset < j->log_used) {
    size_t start = (j->log_head + DIAG_LOG_BYTES - j->log_used + offset) % DIAG_LOG_BYTES;
    size_t left = j->log_used - offset;
    n = left < capacity - 1 ? left : capacity - 1;
    for (size_t i = 0; i < n; ++i)
      out[i] = j->log[(start + i) % DIAG_LOG_BYTES];
  }
  out[n] = 0;
  return n;
}

#ifndef MIOT_HOST_TEST
#include <esp_attr.h>
#include <esp_log.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <stdarg.h>
#include <stdio.h>

RTC_NOINIT_ATTR static diag_journal_t journal;
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static vprintf_like_t next_vprintf;
static bool ready;

/* Skips a colour sequence ("\033[0;31m") at `p`, if there is one. */
static const char *uncoloured(const char *p) {
  if (*p != '\033')
    return p;
  const char *m = strchr(p, 'm');
  return m ? m + 1 : p;
}

static void add(const char *p, size_t length) {
  taskENTER_CRITICAL(&lock);
  diag_journal_add_line(&journal, p, length);
  taskEXIT_CRITICAL(&lock);
}

/* The Wi-Fi library writes a line in two calls: the prefix ("%c (%d) %s:", the level first),
 * then the text. A warning's or an error's prefix waits here for the next call of its task. */
static char held[208];
static size_t held_length;
static TaskHandle_t held_task;

/* Every log line passes here; the warnings and errors are kept. Only those are formatted a
 * second time, on a 208-byte buffer of the caller's stack. */
static int keep(const char *format, va_list args) {
  va_list copy;
  va_copy(copy, args);
  int r = next_vprintf ? next_vprintf(format, args) : vprintf(format, args);
  const char *f = uncoloured(format);
  if (!ready) {
  } else if (held_task) {
    if (held_task == xTaskGetCurrentTaskHandle()) {
      int n = vsnprintf(held + held_length, sizeof(held) - held_length, format, copy);
      if (n > 0)
        held_length +=
            (size_t)n < sizeof(held) - held_length ? (size_t)n : sizeof(held) - held_length - 1;
      add(held, held_length);
    }
    held_task = NULL; /* a prefix waits for one call only */
  } else if (f[0] == '%' && f[1] == 'c' && f[2] == ' ' && f[3] == '(') {
    va_list peek;
    va_copy(peek, copy);
    int level = va_arg(peek, int);
    va_end(peek);
    if (level == 'E' || level == 'W') {
      int n = vsnprintf(held, sizeof(held), format, copy);
      if (n > 0 && (size_t)n < sizeof(held) - 1) {
        held_length = (size_t)n;
        held_task = xTaskGetCurrentTaskHandle();
      }
    }
  } else if ((f[0] == 'E' || f[0] == 'W') && f[1] == ' ' && f[2] == '(') {
    char line[208];
    int n = vsnprintf(line, sizeof(line), format, copy);
    if (n > 0) {
      const char *p = uncoloured(line);
      size_t length = strnlen(p, sizeof(line) - (size_t)(p - line));
      const char *reset = strchr(p, '\033'); /* the colour's end, out */
      if (reset)
        length = (size_t)(reset - p);
      add(p, length);
    }
  }
  va_end(copy);
  return r;
}

void diag_init(void) {
  esp_reset_reason_t reason = esp_reset_reason();
  diag_journal_start(&journal, reason == ESP_RST_POWERON || reason == ESP_RST_BROWNOUT ||
                                   reason == ESP_RST_UNKNOWN);
  ready = true;
  diag_event(DIAG_BOOT, (uint32_t)reason);
  next_vprintf = esp_log_set_vprintf(keep);
}

void diag_event(diag_code_t code, uint32_t arg) {
  if (!ready)
    return;
  uint32_t ms = (uint32_t)(esp_timer_get_time() / 1000);
  taskENTER_CRITICAL(&lock);
  diag_journal_add(&journal, ms, code, arg);
  taskEXIT_CRITICAL(&lock);
}

const diag_journal_t *diag_journal(void) { return &journal; }
#endif
