#pragma once
/* The STM32 side of an MCU update, as docs/rust-rewrite/STOCK_BOOTLOADER.md specifies the stock
 * bootloader: the boot decision (section 4.2), the update window (section 5) and the receiver
 * (section 6). Written from that document for the host tests of the sender; it contains nothing
 * of the manufacturer's firmware and is no substitute for the emulator tests of
 * sim/stock-bootloader or for a unit.
 *
 * The application in front of the bootloader is the part the document does not specify
 * (its question Q1): the model offers the behaviours a sender has to be safe against. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MCU_STAGING_BYTES 0x40000u
#define MCU_PRIMARY_BYTES 0x34000u

typedef enum {
  MCU_APP_ENTERS,  /* answers the offer with a result line, sets the flag, resets after 200 ms */
  MCU_APP_REFUSES, /* answers the offer with `error` and keeps polling */
  MCU_APP_DEAF,    /* does not answer the offer and keeps polling */
  MCU_APP_SILENT,  /* never polls */
} mcu_app_t;

typedef struct {
  /* Flash. */
  uint8_t primary[MCU_PRIMARY_BYTES], staging[MCU_STAGING_BYTES];
  uint8_t flag;
  /* Configuration. */
  mcu_app_t app;
  bool result_with_cr; /* the 14-byte result line: with or without a line end */
  /* The application, once started, announces `model`, `ble_config set` and `mcu_version`, each
   * repeated until it is answered `ok`, and polls only after (this project's firmware after a
   * restart). */
  bool announces;
  /* State. */
  enum { MCU_RUNNING, MCU_RESETTING, MCU_WINDOW, MCU_RECEIVING, MCU_DEAD, MCU_BRICKED } state;
  uint32_t next_ms;
  unsigned passes, failed_waits, budget, crc_requests;
  bool checksum_mode, awaiting_reply, announced;
  uint8_t announce_step;
  uint8_t expected;
  uint32_t write_offset; /* not reset by a second transfer in one session */
  uint8_t packet[1 + 2 + 128 + 2];
  size_t packet_length;
  char line[64];
  size_t line_length;
  uint8_t cancels;
  /* What a test looks at. */
  unsigned announcements;
  unsigned installs, staging_erases, resets, offers_seen, blocks_written, transfers;
  /* To the ESP32. */
  uint8_t out[512];
  size_t out_length;
} mcu_model_t;

/* `image` becomes the running firmware; the staging slot is erased. */
void mcu_model_init(mcu_model_t *mcu, const uint8_t *image, uint32_t length, mcu_app_t app);
void mcu_model_tick(mcu_model_t *mcu, uint32_t now_ms);
void mcu_model_rx(mcu_model_t *mcu, const uint8_t *bytes, size_t size, uint32_t now_ms);
/* Power is cut and returns: the flash is what it is, everything else starts over. */
void mcu_model_power_cycle(mcu_model_t *mcu, uint32_t now_ms);
/* The firmware in the primary slot is this image, whole, and the bootloader starts it. */
bool mcu_model_runs(const mcu_model_t *mcu, const uint8_t *image, uint32_t length);
