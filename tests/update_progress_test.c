/* The update steps (docs/UPDATE_PROGRESS.md): the numbers are a contract with the MCU firmware,
 * so they are pinned here, and the step of a start depends only on what it has shown. */
#include "main/update_progress.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
  /* The map, as documented. */
  assert(UPDATE_STEP_WRITTEN_MAX == 49 && UPDATE_STEP_READY == 50 && UPDATE_STEP_STARTED == 51 &&
         UPDATE_STEP_MAC_CRC_ERROR == 52 && UPDATE_STEP_MAC_OK == 55 && UPDATE_STEP_MATTER == 60 &&
         UPDATE_STEP_WIFI_STARTED == 65 && UPDATE_STEP_NO_NETWORK == 70 &&
         UPDATE_STEP_CONNECTING == 75 && UPDATE_STEP_CONNECTED == 80 && UPDATE_STEP_WORKING == 90 &&
         UPDATE_STEP_WAITING_OWNER == 93 && UPDATE_STEP_KEPT == 97 && UPDATE_STEP_DONE == 100);

  /* Written bytes: 0..49, never 50, whatever the totals. */
  assert(update_progress_written(0, 1000) == 0);
  assert(update_progress_written(500, 1000) == 24);
  assert(update_progress_written(999, 1000) == 48);
  assert(update_progress_written(1000, 1000) == 49);
  assert(update_progress_written(2000, 1000) == 49);
  assert(update_progress_written(5, 0) == 49);
  assert(update_progress_written(0x2000000, 0x4000000) == 24); // 64 MiB: far above a slot
  uint8_t last = 0;
  for (uint64_t written = 0; written <= 1441780; written += 2048) {
    uint8_t step = update_progress_written(written, 1441780);
    assert(step >= last && step <= 49);
    last = step;
  }

  /* A start, in order. */
  update_start_t s = {0};
  assert(update_progress_start(&s) == 51);
  s.mac_read = true;
  assert(update_progress_start(&s) == 55);
  s.matter_started = true;
  assert(update_progress_start(&s) == 60);
  s.station_started = true;
  assert(update_progress_start(&s) == 65);
  s.station_ready = true;
  assert(update_progress_start(&s) == 70); /* no network configured */
  s.working = true;
  assert(update_progress_start(&s) == 90);
  s.working = false;
  s.configured = true;
  assert(update_progress_start(&s) == 75);
  s.addressed = true;
  assert(update_progress_start(&s) == 80);
  s.working = true;
  assert(update_progress_start(&s) == 90);
  s.waiting_owner = true;
  assert(update_progress_start(&s) == 93);
  s.kept = true;
  assert(update_progress_start(&s) == 97);
  s.confirmed = true;
  assert(update_progress_start(&s) == 100);
  /* A MAC CRC error is 52 whatever else holds, 100 included. */
  s.mac_crc_error = true;
  assert(update_progress_start(&s) == 52);
  /* An image that uses that MAC anyway goes on: 52 in place of 55, and 100 once confirmed. */
  s.mac_crc_ignored = true;
  assert(update_progress_start(&s) == 100);
  update_start_t early = {.mac_crc_error = true, .mac_read = true, .mac_crc_ignored = true};
  assert(update_progress_start(&early) == 52);
  early.matter_started = true;
  assert(update_progress_start(&early) == 60);
  /* Every combination stays in 51..100. */
  for (unsigned bits = 0; bits < 1u << 11; ++bits) {
    update_start_t c = {bits & 1,  bits & 2,   bits & 4,   bits & 8,   bits & 16,  bits & 32,
                        bits & 64, bits & 128, bits & 256, bits & 512, bits & 1024, false};
    uint8_t step = update_progress_start(&c);
    assert(step >= 51 && step <= 100);
    assert(step != 100 || (c.confirmed && !c.mac_crc_error));
    assert(!c.mac_crc_error || step == 52);
    c.mac_crc_ignored = true;
    step = update_progress_start(&c);
    assert(step >= 51 && step <= 100);
    assert(!c.mac_crc_error || step != 55);
  }
  puts("update steps: map, written bytes and start steps pass");
  return 0;
}
