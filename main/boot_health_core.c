#include "boot_health_core.h"
#include <string.h>

#define RECORD_MAGIC 0x31484C42u /* "BLH1" */
#define RTC_MAGIC 0x52484C42u    /* "BLHR" */

static uint32_t crc32_raw(uint32_t crc, const uint8_t *data, size_t size) {
  for (size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return crc;
}

uint32_t boot_health_crc32(const void *data, size_t size) {
  return ~crc32_raw(0xFFFFFFFFu, (const uint8_t *)data, size);
}

static void put32(uint8_t *bytes, uint32_t value) {
  for (int i = 0; i < 4; ++i)
    bytes[i] = (uint8_t)(value >> (8 * i));
}
static uint32_t get32(const uint8_t *bytes) {
  return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 |
         (uint32_t)bytes[3] << 24;
}
static bool is_zero(const uint8_t *id) {
  for (int i = 0; i < BOOT_HEALTH_ID_BYTES; ++i)
    if (id[i])
      return false;
  return true;
}
static bool same(const uint8_t *a, const uint8_t *b) { return !memcmp(a, b, BOOT_HEALTH_ID_BYTES); }

_Static_assert(BOOT_HEALTH_RECORD_BYTES == 4 + 2 * BOOT_HEALTH_ID_BYTES + 4 + 4, "record layout");

void boot_health_record_encode(const boot_health_record_t *record, uint8_t *bytes) {
  put32(bytes, RECORD_MAGIC);
  memcpy(bytes + 4, record->confirmed, BOOT_HEALTH_ID_BYTES);
  memcpy(bytes + 4 + BOOT_HEALTH_ID_BYTES, record->trial, BOOT_HEALTH_ID_BYTES);
  put32(bytes + 4 + 2 * BOOT_HEALTH_ID_BYTES, record->boots);
  put32(bytes + BOOT_HEALTH_RECORD_BYTES - 4,
        boot_health_crc32(bytes, BOOT_HEALTH_RECORD_BYTES - 4));
}

bool boot_health_record_decode(const uint8_t *bytes, boot_health_record_t *record) {
  uint32_t boots = get32(bytes + 4 + 2 * BOOT_HEALTH_ID_BYTES);
  if (get32(bytes) != RECORD_MAGIC || boots > 0xFF ||
      get32(bytes + BOOT_HEALTH_RECORD_BYTES - 4) !=
          boot_health_crc32(bytes, BOOT_HEALTH_RECORD_BYTES - 4))
    return false;
  memcpy(record->confirmed, bytes + 4, BOOT_HEALTH_ID_BYTES);
  memcpy(record->trial, bytes + 4 + BOOT_HEALTH_ID_BYTES, BOOT_HEALTH_ID_BYTES);
  record->boots = (uint8_t)boots;
  return true;
}

static uint32_t rtc_check(const boot_health_rtc_t *rtc) {
  return boot_health_crc32(rtc, offsetof(boot_health_rtc_t, check));
}
static void rtc_seal(boot_health_rtc_t *rtc) { rtc->check = rtc_check(rtc); }

/* True once the record reads back as written. A failed write is not fatal to the count: RTC
 * memory carries it until power is lost. */
static bool store_record(boot_health_t *state) {
  uint8_t bytes[BOOT_HEALTH_RECORD_BYTES], stored[BOOT_HEALTH_RECORD_BYTES];
  if (!state->storage_ready)
    return false;
  boot_health_record_encode(&state->record, bytes);
  return state->port->store(state->port->context, bytes) &&
         state->port->load(state->port->context, stored) && !memcmp(bytes, stored, sizeof(bytes));
}

/* Look for the way back. Returns only when the image stays. */
static void give_back(boot_health_t *state) {
  const boot_health_port_t *port = state->port;
  boot_health_rtc_t *rtc = state->rtc;
  /* Already looked in this start: the answer has not changed. A selection that failed is tried
   * again, at most once every BOOT_HEALTH_RETRY_SECONDS. */
  if (state->staying && (!state->select_failed || state->seconds < state->retry_at))
    return;
  state->staying = true;
  state->select_failed = false;
  /* The image over there handed the unit to this one: it has had its starts. Going back would
   * only repeat them, so two images that both fail cannot pass the unit to and fro. */
  if (!is_zero(rtc->rejected) && !same(rtc->rejected, state->image) &&
      port->previous_is(port->context, rtc->rejected))
    return;
  if (!port->previous_bootable(port->context)) {
    state->alone = true;
    return;
  }
  /* A later installation of this same image starts its count afresh. Written before the slot
   * is selected: a power cut in between costs this image another round of starts, no more. */
  state->record.boots = 0;
  (void)store_record(state);
  state->start = rtc->boots;
  rtc->boots = 0;
  memcpy(rtc->rejected, state->image, BOOT_HEALTH_ID_BYTES);
  rtc_seal(rtc);
  if (!port->select_previous(port->context)) {
    /* Nothing was selected, or it could not be read back. Not "kept": the image stays on trial,
     * updates stay held off, and the selection is tried again later in this start and at the
     * next one: the count is put back above the limit. */
    state->select_failed = true;
    rtc->boots = state->record.boots = BOOT_HEALTH_MAX_BOOTS + 1;
    rtc_seal(rtc);
    (void)store_record(state);
    state->retry_at = state->seconds + BOOT_HEALTH_RETRY_SECONDS;
    return;
  }
  state->back = true;
  port->restart(port->context);
}

boot_health_other_t boot_health_core_other(const boot_health_t *state, bool bootable, bool ours,
                                           bool recorded) {
  /* During a trial the check owns the way back and counts every start; a kept image has no
   * other slot worth going to (it holds nothing bootable, or the image that already failed). */
  if (state->pending)
    return BOOT_HEALTH_OTHER_TRIAL;
  if (!bootable)
    return BOOT_HEALTH_OTHER_NONE;
  /* An image of this project is not the confirmed one (the record names the running image), so
   * it starts on trial and comes back here when it cannot be reached. */
  if (ours)
    return BOOT_HEALTH_OTHER_PREVIOUS;
  /* Another project's image is the manufacturer's only when it is the one the first start of this
   * project found beside itself. */
  return recorded ? BOOT_HEALTH_OTHER_STOCK : BOOT_HEALTH_OTHER_UNKNOWN;
}

bool boot_health_core_leave(boot_health_t *state, bool forget) {
  const boot_health_port_t *port = state->port;
  if (state->pending)
    return false;
  /* Towards the stock firmware: an installation of this same image from there later is a first
   * installation again and goes on trial. The record is cleared, and read back, before the
   * selection; when the selection then fails the confirmation is written back. */
  if (forget) {
    memset(state->record.confirmed, 0, BOOT_HEALTH_ID_BYTES);
    state->recorded = false;
    if (!store_record(state)) {
      memcpy(state->record.confirmed, state->image, BOOT_HEALTH_ID_BYTES);
      state->recorded = store_record(state);
      return false;
    }
  }
  if (port->select_previous(port->context))
    return true;
  if (forget) {
    /* If this write is lost too, the image restarts on trial and is confirmed again when it can
     * be reached, or hands the unit to the other slot as asked. */
    memcpy(state->record.confirmed, state->image, BOOT_HEALTH_ID_BYTES);
    state->recorded = store_record(state);
  }
  return false;
}

void boot_health_core_begin(boot_health_t *state, const boot_health_port_t *port,
                            boot_health_rtc_t *rtc, const uint8_t *image) {
  memset(state, 0, sizeof(*state));
  state->port = port;
  state->rtc = rtc;
  memcpy(state->image, image, BOOT_HEALTH_ID_BYTES);
  /* Until the record says otherwise the image is on trial: that is the safe reading of an
   * installation nothing is known about. */
  state->pending = true;
  bool valid = rtc->magic == RTC_MAGIC && rtc->check == rtc_check(rtc);
  if (!valid || !same(rtc->image, image)) {
    uint8_t rejected[BOOT_HEALTH_ID_BYTES] = {0};
    if (valid)
      memcpy(rejected, rtc->rejected, sizeof(rejected));
    memset(rtc, 0, sizeof(*rtc));
    rtc->magic = RTC_MAGIC;
    memcpy(rtc->image, image, BOOT_HEALTH_ID_BYTES);
    memcpy(rtc->rejected, rejected, sizeof(rejected));
  }
  if (rtc->confirmed) {
    rtc_seal(rtc);
    return; /* storage_ready() has the last word; nothing is counted meanwhile */
  }
  if (rtc->boots < 0xFF)
    ++rtc->boots;
  rtc_seal(rtc);
  if (rtc->boots > BOOT_HEALTH_MAX_BOOTS)
    give_back(state);
}

void boot_health_core_storage_ready(boot_health_t *state) {
  uint8_t bytes[BOOT_HEALTH_RECORD_BYTES];
  boot_health_rtc_t *rtc = state->rtc;
  state->storage_ready = true;
  if (!state->port->load(state->port->context, bytes) ||
      !boot_health_record_decode(bytes, &state->record))
    memset(&state->record, 0, sizeof(state->record)); /* none, or damaged: nothing is confirmed */
  state->update = !is_zero(state->record.confirmed) &&
                  state->port->previous_is(state->port->context, state->record.confirmed);
  if (same(state->record.confirmed, state->image)) {
    state->pending = false;
    state->recorded = true;
    rtc->confirmed = 1;
    rtc->boots = 0;
    memset(rtc->rejected, 0, sizeof(rtc->rejected));
    rtc_seal(rtc);
    return;
  }
  if (!same(state->record.trial, state->image)) {
    memcpy(state->record.trial, state->image, BOOT_HEALTH_ID_BYTES);
    state->record.boots = 0;
  }
  /* This start, counted in both places; the higher count wins, so neither a power cut (which
   * empties RTC memory) nor a record that could not be written lets the image start for ever. */
  uint8_t boots = state->record.boots < 0xFF ? (uint8_t)(state->record.boots + 1) : 0xFF;
  if (rtc->confirmed) {
    /* RTC memory said confirmed and the record does not: the record decides. */
    rtc->confirmed = 0;
    rtc->boots = 0;
  }
  if (rtc->boots > boots)
    boots = rtc->boots;
  state->record.boots = rtc->boots = boots;
  rtc_seal(rtc);
  store_record(state);
  /* No way back (a one-slot table, or nothing bootable in the other slot): the image stays
   * whatever this start shows, so it is known now, not at the deadline after three restarts.
   * It is still confirmed when it earns it. Nothing that waits for a way back to close (the
   * Wi-Fi broker's ArmFailSafe check, boot_health_may_return()) waits for this one. */
  if (!state->port->previous_bootable(state->port->context)) {
    state->alone = state->staying = true;
    return;
  }
  if (boots > BOOT_HEALTH_MAX_BOOTS)
    give_back(state);
}

static bool confirm(boot_health_t *state) {
  boot_health_rtc_t *rtc = state->rtc;
  if (!state->pending)
    return true;
  /* First the bootloader, if it is one that waits for this; then the record. In the other order
   * a power cut in between would leave a confirmed image that such a bootloader drops. A
   * bootloader that was not told would drop it as well: the image stays on trial. */
  if (!state->port->acknowledge(state->port->context))
    return false;
  memcpy(state->record.confirmed, state->image, BOOT_HEALTH_ID_BYTES);
  memset(state->record.trial, 0, sizeof(state->record.trial));
  state->record.boots = 0;
  /* A record that cannot be written leaves the confirmation in RTC memory: the image is not
   * started on trial again by a reset in this start, but it is by the next one that reads the
   * record, and it is not reported as confirmed (state->recorded). */
  state->recorded = store_record(state);
  rtc->confirmed = 1;
  rtc->boots = 0;
  memset(rtc->rejected, 0, sizeof(rtc->rejected));
  rtc_seal(rtc);
  state->pending = false;
  state->staying = false;
  state->select_failed = false;
  return true;
}

void boot_health_core_fail(boot_health_t *state) {
  if (!state->pending || state->staying)
    return;
  if (state->rtc->boots < BOOT_HEALTH_MAX_BOOTS) {
    state->start = state->rtc->boots;
    state->back = false;
    state->port->restart(state->port->context); /* the next start is counted like this one */
    return;
  }
  give_back(state);
}

boot_health_wait_t boot_health_core_missing(const boot_health_t *state,
                                            const boot_health_evidence_t *evidence) {
  if (!evidence->local)
    return BOOT_HEALTH_LOCAL;
  /* No network configured. An update of this firmware is judged on working alone: its owner sets
   * the unit up when they choose. Over anything else, the stock firmware on a first installation
   * above all, an image nobody can reach is not kept: it gives the unit back. */
  if (!evidence->configured)
    return state->update ? BOOT_HEALTH_NOTHING : BOOT_HEALTH_NETWORK;
  if (!evidence->addressed)
    return BOOT_HEALTH_NETWORK;
  if (evidence->fabric)
    return BOOT_HEALTH_NOTHING;
  /* No fabric: an open commissioning window on the network the unit is addressed on is how it
   * gets one, so it is reachable (owner's decision of 2026-12-09: a unit commissioned right after
   * an update must not meet a refused ArmFailSafe). */
  if (evidence->window)
    return BOOT_HEALTH_NOTHING;
  if (!evidence->lan)
    return BOOT_HEALTH_NETWORK;
  return state->update || evidence->answered ? BOOT_HEALTH_NOTHING : BOOT_HEALTH_REQUEST;
}

boot_health_wait_t boot_health_core_tick(boot_health_t *state,
                                         const boot_health_evidence_t *evidence, unsigned seconds) {
  state->seconds = seconds;
  if (!state->pending)
    return BOOT_HEALTH_NOTHING;
  boot_health_wait_t missing = boot_health_core_missing(state, evidence);
  state->missing = (uint8_t)missing;
  if (missing == BOOT_HEALTH_NOTHING && confirm(state))
    return missing;
  if (state->select_failed)
    give_back(state);
  else if (seconds >= (missing == BOOT_HEALTH_LOCAL || !evidence->configured
                           ? BOOT_HEALTH_LOCAL_SECONDS
                           : BOOT_HEALTH_REACH_SECONDS))
    boot_health_core_fail(state);
  return missing;
}

/* ---- image ---- */

bool boot_image_bootable(const boot_image_reader_t *reader, uint32_t slot_bytes) {
  uint8_t block[256];
  uint8_t header[24];
  uint8_t checksum = 0xEF;
  if (slot_bytes < sizeof(header) || !reader->read(reader->context, 0, header, sizeof(header)))
    return false;
  unsigned segments = header[1];
  /* Magic, at least one and at most sixteen segments, chip identifier 0 (ESP32). */
  if (header[0] != 0xE9 || segments == 0 || segments > 16 || header[12] || header[13])
    return false;
  bool digest = header[23] != 0;
  reader->hash_start(reader->context);
  reader->hash_update(reader->context, header, sizeof(header));
  uint32_t offset = sizeof(header);
  bool ok = true;
  for (unsigned segment = 0; ok && segment < segments; ++segment) {
    uint8_t segment_header[8];
    ok = slot_bytes - offset >= sizeof(segment_header) &&
         reader->read(reader->context, offset, segment_header, sizeof(segment_header));
    if (!ok)
      break;
    reader->hash_update(reader->context, segment_header, sizeof(segment_header));
    offset += sizeof(segment_header);
    uint32_t length = get32(segment_header + 4);
    ok = length % 4 == 0 && length <= slot_bytes - offset;
    while (ok && length) {
      size_t part = length < sizeof(block) ? length : sizeof(block);
      ok = reader->read(reader->context, offset, block, part);
      if (!ok)
        break;
      for (size_t i = 0; i < part; ++i)
        checksum ^= block[i];
      reader->hash_update(reader->context, block, part);
      offset += (uint32_t)part;
      length -= (uint32_t)part;
    }
  }
  /* Padding to a multiple of sixteen bytes; the checksum is its last byte. */
  uint32_t padding = 16 - offset % 16;
  ok = ok && slot_bytes - offset >= padding + (digest ? 32u : 0u) &&
       reader->read(reader->context, offset, block, padding) && block[padding - 1] == checksum;
  if (ok)
    reader->hash_update(reader->context, block, padding);
  uint8_t computed[32];
  reader->hash_finish(reader->context, computed);
  if (ok && digest)
    ok = reader->read(reader->context, offset + padding, block, 32) && !memcmp(block, computed, 32);
  return ok;
}

/* ---- otadata ---- */

static bool entry_valid(const uint8_t *entry, uint32_t *sequence) {
  *sequence = get32(entry);
  /* The CRC ESP-IDF stores: of the sequence number alone, started at zero. */
  return *sequence != 0xFFFFFFFFu && get32(entry + 28) == ~crc32_raw(0, entry, 4);
}

int boot_otadata_selected(const uint8_t *first, const uint8_t *second, unsigned slots) {
  uint32_t sequence[2];
  bool valid[2] = {entry_valid(first, &sequence[0]), entry_valid(second, &sequence[1])};
  if (!slots || (!valid[0] && !valid[1]))
    return -1;
  uint32_t highest =
      valid[0] && (!valid[1] || sequence[0] >= sequence[1]) ? sequence[0] : sequence[1];
  return (int)((highest - 1) % slots);
}

bool boot_otadata_plan(const uint8_t *first, const uint8_t *second, unsigned slots,
                       unsigned running_slot, unsigned target_slot, boot_otadata_plan_t *plan) {
  uint32_t sequence[2];
  bool valid[2] = {entry_valid(first, &sequence[0]), entry_valid(second, &sequence[1])};
  if (slots < 2 || running_slot >= slots || target_slot >= slots || running_slot == target_slot)
    return false;
  /* Keep the entry that starts the running slot, the higher one if both do; without such an
   * entry keep the higher valid one. The other sector is rewritten. */
  int keep = -1;
  uint32_t highest = 0;
  for (int i = 0; i < 2; ++i) {
    if (!valid[i])
      continue;
    if (sequence[i] > highest)
      highest = sequence[i];
    bool runs = (sequence[i] - 1) % slots == running_slot;
    bool kept_runs = keep >= 0 && (sequence[keep] - 1) % slots == running_slot;
    if (keep < 0 || (runs && !kept_runs) || (runs == kept_runs && sequence[i] > sequence[keep]))
      keep = i;
  }
  if (highest > 0xFFFFFFFFu - 2 * slots)
    return false;
  uint32_t next = highest + 1;
  while ((next - 1) % slots != target_slot)
    ++next;
  plan->sector = keep == 0 ? 1 : 0;
  /* Sequence number, an unused label and a state field left as erased flash ("undefined": no
   * bootloader treats the entry specially), then the CRC. */
  memset(plan->entry, 0xFF, sizeof(plan->entry));
  put32(plan->entry, next);
  put32(plan->entry + 28, ~crc32_raw(0, plan->entry, 4));
  return true;
}
