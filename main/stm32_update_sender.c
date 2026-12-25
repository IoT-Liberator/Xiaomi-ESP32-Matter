/* 3H controller update sender. The MCU polls for the offer, then its bootloader
 * requests the first XMODEM-CRC block. See docs/MCU_UPDATE.md for the handoff,
 * transfer limits and separate check of the running image. */
#include "stm32_update_sender.h"
#include <string.h>

#define SOH 0x01
#define EOT 0x04
#define ACK 0x06
#define NAK 0x15
#define CAN 0x18
#define CRC_REQUEST 0x43 /* 'C' */
#define PAD 0x1A
/* The bootloader takes a reply whose second word starts with update_fw; this is the line the
 * emulator tests of the bootloader offer with. */
static const char offer[] = "down update_fw\r";
static const char poll[] = "get_down";
static const char result[] = "result ";
#define RESULT_HEAD (sizeof(result) - 1)

/* Whether the line starts with `word` (`whole`: is exactly it). */
static bool starts(const stm32_update_sender_t *s, const char *word, bool whole) {
  size_t n = strlen(word), kept = n < sizeof(s->head) ? n : sizeof(s->head);
  return s->line_length >= n && (!whole || s->line_length == n) && !memcmp(s->head, word, kept);
}

/* A line of the application that is neither the poll nor `result` gets the reply the MIIO engine
 * (main/miot_protocol.c) would give, so that the application goes on to poll whatever it said: a
 * restarted one repeats an unanswered line for ever. `model <m>`, `ble_config set` and
 * `mcu_version <v>`, the identity it announces after a restart, also mark the restart. */
static const char *reply(stm32_update_sender_t *s) {
  if (starts(s, "model ", false) || starts(s, "mcu_version ", false) ||
      starts(s, "ble_config set ", false)) {
    s->peer_restarted = true;
    return "ok\r";
  }
  /* The original application of 4 and 4 Pro waits for it. */
  if (PURIFIER_COMPANION &&
      (starts(s, "set_mcu_auto_ota ", false) || starts(s, "mcu_boot ", false)))
    return "ok\r";
  if (starts(s, "properties_changed ", false) || starts(s, "event_occured ", false))
    return "ok\r";
  if (starts(s, "net", true))
    return "updating\r"; /* the screen shows an update: it is one */
  if (starts(s, "time", true) || starts(s, "time posix", true))
    return "0\r"; /* no time is given to the MCU during a transfer */
  /* Anything else, `error` and noise included, gets nothing: a line the application sends
   * unprompted is one of the above, and nothing is sent to a peer that might be a receiver. */
  return NULL;
}
/* The bootloader's `result` line is 14 bytes; whether a CR ends it is not specified. */
#define RESULT_BYTES 14u

void stm32_update_sender_start(stm32_update_sender_t *sender, uint32_t length,
                               stm32_update_source_t source, void *context, uint32_t now_ms) {
  memset(sender, 0, sizeof(*sender));
  sender->source = source;
  sender->context = context;
  sender->length = length;
  sender->deadline = now_ms + STM32_UPDATE_POLL_MS;
  sender->end = now_ms + STM32_UPDATE_TOTAL_MS;
}

bool stm32_update_sender_started(const stm32_update_sender_t *sender) {
  return sender->phase == STM32_UPDATE_BLOCKS || sender->phase == STM32_UPDATE_ENDING ||
         sender->phase == STM32_UPDATE_SENT ||
         (sender->phase == STM32_UPDATE_STOPPED && sender->error > STM32_UPDATE_NOT_ACCEPTED);
}

unsigned stm32_update_sender_percent(const stm32_update_sender_t *sender) {
  return sender->length ? (unsigned)((uint64_t)sender->offset * 100u / sender->length) : 0;
}

static bool due(uint32_t now, uint32_t deadline) { return (int32_t)(now - deadline) >= 0; }

/* Stopping after the receiver started tells it so: two cancel bytes, which it acknowledges
 * before it goes back to polling. Before that there is nothing to cancel. */
static size_t stop(stm32_update_sender_t *sender, stm32_update_error_t error, uint8_t *tx) {
  bool receiving = sender->phase == STM32_UPDATE_BLOCKS || sender->phase == STM32_UPDATE_ENDING;
  sender->phase = STM32_UPDATE_STOPPED;
  sender->error = error;
  if (!receiving || error == STM32_UPDATE_CANCELLED)
    return 0;
  tx[0] = tx[1] = CAN;
  return 2;
}

static size_t send_block(stm32_update_sender_t *sender, uint32_t now, uint8_t *tx) {
  uint32_t left = sender->length - sender->offset;
  size_t part = left < STM32_UPDATE_BLOCK ? left : STM32_UPDATE_BLOCK;
  uint8_t number = (uint8_t)(sender->offset / STM32_UPDATE_BLOCK + 1u);
  uint16_t crc = 0;
  tx[0] = SOH;
  tx[1] = number;
  tx[2] = (uint8_t)~number;
  memset(tx + 3, PAD, STM32_UPDATE_BLOCK);
  if (!sender->source(sender->context, sender->offset, tx + 3, part))
    return stop(sender, STM32_UPDATE_SOURCE, tx);
  if (PURIFIER_COMPANION && part < STM32_UPDATE_BLOCK - 1u) /* one end mark, then erased flash */
    memset(tx + 4 + part, 0xFF, STM32_UPDATE_BLOCK - part - 1u);
  for (size_t i = 0; i < STM32_UPDATE_BLOCK; ++i) {
    crc ^= (uint16_t)(tx[3 + i] << 8);
    for (unsigned bit = 0; bit < 8; ++bit)
      crc = (uint16_t)((crc & 0x8000u) ? (crc << 1) ^ 0x1021u : crc << 1);
  }
  sender->deadline = now + STM32_UPDATE_REPLY_MS;
  if (PURIFIER_COMPANION && sender->checksum) {
    uint8_t sum = 0;
    for (size_t i = 0; i < STM32_UPDATE_BLOCK; ++i)
      sum = (uint8_t)(sum + tx[3 + i]);
    tx[3 + STM32_UPDATE_BLOCK] = sum;
    return STM32_UPDATE_TX_MAX - 1u;
  }
  tx[3 + STM32_UPDATE_BLOCK] = (uint8_t)(crc >> 8);
  tx[4 + STM32_UPDATE_BLOCK] = (uint8_t)crc;
  return STM32_UPDATE_TX_MAX;
}

static size_t send_end(stm32_update_sender_t *sender, uint32_t now, uint8_t *tx) {
  sender->phase = STM32_UPDATE_ENDING;
  sender->deadline = now + STM32_UPDATE_REPLY_MS;
  tx[0] = EOT;
  return 1;
}

static size_t again(stm32_update_sender_t *sender, uint32_t now, uint8_t *tx) {
  if (++sender->retries > STM32_UPDATE_RETRIES)
    return stop(sender,
                sender->phase == STM32_UPDATE_ENDING ? STM32_UPDATE_NOT_CONFIRMED
                                                     : STM32_UPDATE_NO_REPLY,
                tx);
  return sender->phase == STM32_UPDATE_ENDING ? send_end(sender, now, tx)
                                              : send_block(sender, now, tx);
}

/* Before the transfer the peer speaks lines. The poll may follow other bytes without a line end
 * between them; `result` starts a line; every other line is answered as the MIIO engine would
 * (reply()), or a restarted application never polls (it restarted after the hand-over). */
static size_t text(stm32_update_sender_t *sender, uint8_t byte, uint32_t now, uint8_t *tx) {
  bool is_result = sender->line_length >= RESULT_HEAD && !memcmp(sender->head, result, RESULT_HEAD);
  if (PURIFIER_COMPANION && byte == NAK && sender->phase == STM32_UPDATE_OFFERED &&
      sender->result_seen) {
    sender->checksum = true;
    sender->phase = STM32_UPDATE_BLOCKS;
    return send_block(sender, now, tx);
  }
  if (byte == CRC_REQUEST && sender->phase == STM32_UPDATE_OFFERED &&
      (sender->result_seen ||
       (!PURIFIER_COMPANION && is_result && sender->line_length >= RESULT_BYTES))) {
    sender->phase = STM32_UPDATE_BLOCKS;
    return send_block(sender, now, tx);
  }
  if (byte == '\n')
    return 0;
  if (byte != '\r') {
    if (sender->line_length < sizeof(sender->head))
      sender->head[sender->line_length] = (char)byte;
    if (sender->line_length < 255)
      ++sender->line_length;
    memmove(sender->tail, sender->tail + 1, sizeof(sender->tail) - 1);
    sender->tail[sizeof(sender->tail) - 1] = (char)byte;
    return 0;
  }
  bool polled = sender->line_length >= sizeof(sender->tail) &&
                !memcmp(sender->tail, poll, sizeof(sender->tail));
  const char *answer = !polled && !is_result && sender->line_length ? reply(sender) : NULL;
  sender->line_length = 0;
  if (answer) {
    memcpy(tx, answer, strlen(answer));
    return strlen(answer);
  }
  if (!polled) {
    /* all but the 3H: only `ready` starts a transfer, and it is answered. `busy` leaves the
     * offer to run out. */
    if (PURIFIER_COMPANION && is_result && sender->phase == STM32_UPDATE_OFFERED &&
        !memcmp(sender->head, "result \"ready\"", 14)) {
      sender->result_seen = true;
      memcpy(tx, "ok\r", 3);
      return 3;
    }
    if (!PURIFIER_COMPANION && is_result && sender->phase == STM32_UPDATE_OFFERED)
      sender->result_seen = true;
    return 0;
  }
  /* A poll right after an offer was sent before the peer saw it (STM32_UPDATE_STALE_POLL_MS). */
  if (sender->offers && (uint32_t)(now - sender->offered_at) < STM32_UPDATE_STALE_POLL_MS)
    return 0;
  /* A poll after an offer: the peer that took the offer has restarted into its bootloader, or
   * the peer does not know the offer. A few offers tell the two apart. */
  if (PURIFIER_COMPANION && sender->offers >= STM32_UPDATE_OFFERS &&
      (uint32_t)(now - sender->offered_at) < STM32_UPDATE_LATE_OFFER_MS)
    return 0;
  if (sender->offers >= STM32_UPDATE_OFFERS + STM32_UPDATE_LATE_OFFERS)
    return stop(sender, STM32_UPDATE_NOT_ACCEPTED, tx);
  ++sender->offers;
  sender->phase = STM32_UPDATE_OFFERED;
  sender->result_seen = false;
  sender->deadline = now + STM32_UPDATE_START_MS;
  sender->offered_at = now;
  memcpy(tx, offer, sizeof(offer) - 1);
  return sizeof(offer) - 1;
}

size_t stm32_update_sender_step(stm32_update_sender_t *sender, const uint8_t *rx, size_t size,
                                uint32_t now_ms, uint8_t *tx, size_t *tx_size) {
  size_t used = 0;
  *tx_size = 0;
  if (sender->phase >= STM32_UPDATE_SENT)
    return size; /* finished: whatever arrives is not for the sender */
  while (used < size && !*tx_size && sender->phase < STM32_UPDATE_SENT) {
    uint8_t byte = rx[used++];
    if (sender->phase <= STM32_UPDATE_OFFERED) {
      *tx_size = text(sender, byte, now_ms, tx);
    } else if (byte == CAN) {
      *tx_size = stop(sender, STM32_UPDATE_CANCELLED, tx);
    } else if (byte == NAK) {
      *tx_size = again(sender, now_ms, tx);
    } else if (byte == ACK && sender->phase == STM32_UPDATE_ENDING) {
      sender->phase = STM32_UPDATE_SENT;
    } else if (byte == ACK) {
      /* Only an acknowledgement moves the transfer on. */
      uint32_t left = sender->length - sender->offset;
      sender->offset += left < STM32_UPDATE_BLOCK ? left : STM32_UPDATE_BLOCK;
      sender->retries = 0;
      *tx_size = sender->offset < sender->length ? send_block(sender, now_ms, tx)
                                                 : send_end(sender, now_ms, tx);
    }
    /* Anything else, a repeated block request included, is not an answer: the clock decides. */
  }
  if (*tx_size || sender->phase >= STM32_UPDATE_SENT)
    return used;
  if (due(now_ms, sender->end))
    *tx_size = stop(sender, STM32_UPDATE_TIMEOUT, tx);
  else if (due(now_ms, sender->deadline)) {
    if (sender->phase == STM32_UPDATE_WAIT_POLL)
      *tx_size = stop(sender, STM32_UPDATE_NO_POLL, tx);
    else if (sender->phase == STM32_UPDATE_OFFERED)
      *tx_size = stop(sender, STM32_UPDATE_NOT_ACCEPTED, tx);
    else
      *tx_size = again(sender, now_ms, tx);
  }
  return used;
}
