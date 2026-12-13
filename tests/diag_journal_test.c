#include "diag_journal.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static diag_journal_t j;

int main(void) {
  memset(&j, 0xA5, sizeof(j)); /* RTC memory after a power cut: anything */
  diag_journal_start(&j, true);
  assert(j.boots == 1 && j.count == 0 && j.log_used == 0);

  /* Events: the newest DIAG_EVENTS kept, oldest first. */
  for (uint32_t i = 0; i < DIAG_EVENTS + 5; ++i)
    diag_journal_add(&j, i, DIAG_WINDOW_OPEN, i);
  diag_event_t out[DIAG_EVENTS];
  assert(diag_journal_copy_events(&j, out, DIAG_EVENTS) == DIAG_EVENTS);
  assert(out[0].arg == 5 && out[DIAG_EVENTS - 1].arg == DIAG_EVENTS + 4);
  assert(diag_journal_copy_events(&j, out, 3) == 3 && out[0].arg == DIAG_EVENTS + 2);

  /* A software restart keeps everything and counts the start; a power cut clears. */
  diag_journal_start(&j, false);
  assert(j.boots == 2 && j.count == DIAG_EVENTS);
  diag_journal_add(&j, 7, DIAG_BOOT, 3);
  assert(diag_journal_copy_events(&j, out, 1) == 1 && out[0].boot == 2 && out[0].code == DIAG_BOOT);
  diag_journal_start(&j, true);
  assert(j.boots == 1 && j.count == 0);

  /* Lines: whole lines only, oldest dropped first, newlines inside a line flattened. */
  char buffer[DIAG_LOG_BYTES + 1];
  diag_journal_add_line(&j, "E (1) a: first\n", 15);
  diag_journal_add_line(&j, "W (2) b: two\nlines", 18);
  assert(diag_journal_copy_log(&j, 0, buffer, sizeof(buffer)) == 34);
  assert(!strcmp(buffer, "E (1) a: first\nW (2) b: two lines\n"));
  assert(diag_journal_copy_log(&j, 15, buffer, 6) == 5 && !strcmp(buffer, "W (2)"));
  assert(diag_journal_copy_log(&j, 99, buffer, sizeof(buffer)) == 0 && buffer[0] == 0);
  char line[300];
  memset(line, 'x', sizeof(line));
  for (int i = 0; i < 40; ++i) {
    snprintf(line, 12, "E (%04d) z:", i);
    line[11] = ' ';
    diag_journal_add_line(&j, line, sizeof(line)); /* cut to 200 */
  }
  assert(j.log_used <= DIAG_LOG_BYTES);
  size_t n = diag_journal_copy_log(&j, 0, buffer, sizeof(buffer));
  assert(n == j.log_used && buffer[n - 1] == '\n');
  assert(!strncmp(buffer, "E (", 3)); /* starts at a line's start */
  assert(strstr(buffer, "E (0039) z:") && !strstr(buffer, "E (0000) z:"));
  for (size_t i = 0, start = 0; i < n; ++i)
    if (buffer[i] == '\n') {
      assert(i - start == 200);
      start = i + 1;
    }

  /* A journal whose indexes are out of range (a torn write before a restart) starts over. */
  j.head = DIAG_EVENTS + 1;
  diag_journal_start(&j, false);
  assert(j.count == 0 && j.log_used == 0 && j.boots == 1);
  puts("Diagnostic journal fixtures passed");
  return 0;
}
