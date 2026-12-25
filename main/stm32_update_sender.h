#pragma once
/* 3H update sender for the original STM32 bootloader (docs/MCU_UPDATE.md).
 * The caller supplies the clock, incoming UART bytes and image source, and writes
 * each reply to the UART. The sender needs no heap or direct flash access.
 *
 * The sender offers `down update_fw` on a `get_down` poll. Transfer starts after a
 * `result` line and the first block request. Each acknowledgement advances the
 * 128-byte XMODEM-CRC transfer. A second transfer needs a new bootloader session. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "purifier_profile.h"

#ifdef __cplusplus
extern "C" {
#endif

#define STM32_UPDATE_BLOCK 128u
/* Room the caller gives for one step's output: a block with its header and check value. */
#define STM32_UPDATE_TX_MAX (STM32_UPDATE_BLOCK + 5u)

#define STM32_UPDATE_POLL_MS 5000u /* a poll must arrive: the window polls every 0.2 s */
/* The bootloader of 4, 4 Pro and Smartmi and the application of the Elite are offered an image as
 * its original ESP32 firmware does it: `ok` to its `result "ready"`, up to 32 s for the first
 * request, and 25 tries of a second for one block. */
/* Offer to first block request: on the 3H three sector erases. */
#define STM32_UPDATE_START_MS (PURIFIER_COMPANION ? 35000u : 15000u)
/* A block or the end of transmission to its answer. */
#define STM32_UPDATE_REPLY_MS (PURIFIER_COMPANION ? 1000u : 3000u)
#define STM32_UPDATE_TOTAL_MS (PURIFIER_COMPANION ? 300000u : 180000u) /* the whole transfer */
#define STM32_UPDATE_RETRIES (PURIFIER_COMPANION ? 25u : 8u) /* of one block, and of the end */
#define STM32_UPDATE_OFFERS 3u /* the application, then the bootloader, and one spare */
/* The original Smartmi application takes 2.2 s from the offer to its restart and goes on polling
 * meanwhile. After the first three, all but the 3H get a few more offers this far apart. */
#define STM32_UPDATE_LATE_OFFERS (PURIFIER_COMPANION ? 3u : 0u)
#define STM32_UPDATE_LATE_OFFER_MS 3000u
/* A poll sooner than this after an offer was on its way before the offer: polls queued while
 * the image was being checked, read in one go. Only a later poll answers the offer. */
#define STM32_UPDATE_STALE_POLL_MS 100u

typedef enum {
  STM32_UPDATE_WAIT_POLL, /* nothing sent yet */
  STM32_UPDATE_OFFERED,   /* offer sent, the peer has not asked for a block */
  STM32_UPDATE_BLOCKS,    /* the bootloader erased its staging slot and is receiving */
  STM32_UPDATE_ENDING,    /* all blocks acknowledged, end of transmission sent */
  STM32_UPDATE_SENT,      /* end of transmission acknowledged */
  STM32_UPDATE_STOPPED,   /* see error */
} stm32_update_phase_t;

typedef enum {
  STM32_UPDATE_OK,
  STM32_UPDATE_NO_POLL,       /* the MCU did not poll: nothing was sent */
  STM32_UPDATE_NOT_ACCEPTED,  /* offered, and the MCU never asked for a block */
  STM32_UPDATE_CANCELLED,     /* the receiver cancelled */
  STM32_UPDATE_NO_REPLY,      /* a block was not acknowledged within its retries */
  STM32_UPDATE_SOURCE,        /* the image could not be read */
  STM32_UPDATE_NOT_CONFIRMED, /* every block acknowledged, the end of transmission not */
  STM32_UPDATE_TIMEOUT,       /* the whole transfer took too long */
} stm32_update_error_t;

/* Fills `size` bytes of the image from `offset`. */
typedef bool (*stm32_update_source_t)(void *context, uint32_t offset, uint8_t *data, size_t size);

typedef struct {
  stm32_update_source_t source;
  void *context;
  uint32_t length, offset, deadline, end, offered_at;
  uint8_t phase, error, offers, retries;
  bool result_seen;
  bool checksum; /* the receiver asked for an 8-bit sum instead of the CRC */
  /* The MCU's application announced itself (`model`, `mcu_version`): it has restarted. */
  bool peer_restarted;
  uint8_t line_length;    /* saturates */
  char head[15], tail[8]; /* the line's first bytes; the last eight */
} stm32_update_sender_t;

void stm32_update_sender_start(stm32_update_sender_t *sender, uint32_t length,
                               stm32_update_source_t source, void *context, uint32_t now_ms);
/* One step: at most one output. Consumes received bytes up to the one that produced output and
 * returns how many it consumed; call again with the rest. With no bytes it only looks at the
 * clock. A finished sender consumes everything and sends nothing. `tx` has room for
 * STM32_UPDATE_TX_MAX bytes. */
size_t stm32_update_sender_step(stm32_update_sender_t *sender, const uint8_t *rx, size_t size,
                                uint32_t now_ms, uint8_t *tx, size_t *tx_size);
/* True from the moment the bootloader has erased its staging slot for this transfer. */
bool stm32_update_sender_started(const stm32_update_sender_t *sender);
unsigned stm32_update_sender_percent(const stm32_update_sender_t *sender);

#ifdef __cplusplus
}
#endif
