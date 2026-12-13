#pragma once
/* A journal that survives a software restart (docs/DIAG_JOURNAL.md): the last events of the
 * Matter commissioning, the Cloud and the restarts, and the last warning and error lines of the
 * log, in RTC memory that a power cut clears. Read by an authenticated MIIO LAN caller
 * (`diag.get`), so a unit that is mounted, without its UART, can say what happened. Nothing
 * secret is ever written to it: no code, passcode, token or key. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  DIAG_BOOT = 1,          /* arg: esp_reset_reason() */
  DIAG_RESTART_SCHEDULED, /* arg 0: asked by the MCU or a miIO request; 1: an update installed */
  DIAG_WINDOW_OPEN,       /* arg: 1 basic (ours), 2 enhanced (an admin's) */
  DIAG_WINDOW_CLOSED,
  DIAG_SESSION,      /* a secure session: arg = type (1 PASE, 2 CASE) << 8 | transport */
  DIAG_PASE_STARTED, /* a commissioner began a PASE in the open window */
  DIAG_FAIL_SAFE_EXPIRED,
  DIAG_COMMISSIONED,   /* arg: fabric count */
  DIAG_FABRIC_REMOVED, /* arg: fabric count */
  DIAG_OTS_ONLINE,
  DIAG_OTS_CLOSED, /* its reason is the warning line in the log ring */
  DIAG_PANEL_CODE_SHOWN,
  DIAG_PANEL_CODE_HIDDEN,
  DIAG_NETWORK_STATE, /* arg: index of "unprov","uap","offline","local","cloud","updating" */
  DIAG_PASE_STOPPED,  /* that commissioning session ended: failed, or commissioning over */
} diag_code_t;

typedef struct {
  uint32_t ms;   /* since that start */
  uint16_t boot; /* the start it belongs to, counted since the power came */
  uint8_t code;  /* diag_code_t */
  uint8_t reserved;
  uint32_t arg;
} diag_event_t;

#define DIAG_EVENTS 48
#define DIAG_LOG_BYTES 2048

typedef struct {
  uint32_t magic;
  uint16_t boots;
  uint16_t head;  /* next event slot */
  uint16_t count; /* events held, at most DIAG_EVENTS */
  uint16_t log_head;
  uint16_t log_used;
  uint16_t reserved;
  diag_event_t events[DIAG_EVENTS];
  char log[DIAG_LOG_BYTES]; /* a ring of whole lines, each ended by '\n' */
} diag_journal_t;

/* The core, on a journal given to it (host tests). */
void diag_journal_start(diag_journal_t *j, bool power_on);
void diag_journal_add(diag_journal_t *j, uint32_t ms, diag_code_t code, uint32_t arg);
void diag_journal_add_line(diag_journal_t *j, const char *line, size_t length);
size_t diag_journal_copy_events(const diag_journal_t *j, diag_event_t *out, size_t max);
/* The log, oldest first, from `offset`; returns the bytes copied and NUL-terminates `out`. */
size_t diag_journal_copy_log(const diag_journal_t *j, size_t offset, char *out, size_t capacity);

/* The unit's own journal. */
void diag_init(void);
void diag_event(diag_code_t code, uint32_t arg);
const diag_journal_t *diag_journal(void);

#ifdef __cplusplus
}
#endif
