#include "bootloader_model.h"
#include "flash_model.h"
#include <string.h>

#define SOH 0x01
#define STX 0x02
#define EOT 0x04
#define ACK 0x06
#define NAK 0x15
#define CAN 0x18

static uint32_t word(const uint8_t *b) {
  return b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}
static void say(mcu_model_t *mcu, const void *bytes, size_t size) {
  if (mcu->out_length + size <= sizeof(mcu->out)) {
    memcpy(mcu->out + mcu->out_length, bytes, size);
    mcu->out_length += size;
  }
}
static void say_byte(mcu_model_t *mcu, uint8_t byte) { say(mcu, &byte, 1); }

/* Section 2: CRC over [8, length), in the first word; length in the second. */
static bool slot_valid(const uint8_t *slot, uint32_t minimum, uint32_t maximum, uint32_t room) {
  uint32_t length = word(slot + 4);
  return length >= minimum && length <= maximum && length <= room &&
         flash_model_crc(slot + 8, length - 8) == word(slot);
}

/* Section 4.2, flag zero. Lengths beyond the slots are not modelled (the sender never sends
 * them; the store never holds them). */
static void boot(mcu_model_t *mcu, uint32_t now) {
  ++mcu->resets;
  mcu->line_length = 0;
  mcu->packet_length = 0;
  mcu->write_offset = 0;
  if (mcu->flag) { /* any other value opens the window */
    mcu->state = MCU_WINDOW;
    mcu->passes = 0;
    mcu->awaiting_reply = false;
    mcu->next_ms = now + 100;
    return;
  }
  bool differs = word(mcu->staging) != word(mcu->primary);
  if (differs && word(mcu->staging) != 0 &&
      slot_valid(mcu->staging, 0x1001, 0x74000, MCU_PRIMARY_BYTES)) {
    memset(mcu->primary, 0xFF, sizeof(mcu->primary));
    memcpy(mcu->primary, mcu->staging, word(mcu->staging + 4));
    ++mcu->installs;
  }
  if (word(mcu->primary) == 0 || slot_valid(mcu->primary, 0x1000, 0x73FFF, MCU_PRIMARY_BYTES)) {
    mcu->state = MCU_RUNNING;
    mcu->announced = false;
    mcu->announce_step = 0;
    mcu->next_ms = now + 300;
    return;
  }
  memset(mcu->primary, 0xFF, sizeof(mcu->primary)); /* erased, then reset for ever */
  mcu->state = MCU_BRICKED;
}

void mcu_model_init(mcu_model_t *mcu, const uint8_t *image, uint32_t length, mcu_app_t app) {
  memset(mcu, 0, sizeof(*mcu));
  memset(mcu->primary, 0xFF, sizeof(mcu->primary));
  memset(mcu->staging, 0xFF, sizeof(mcu->staging));
  memcpy(mcu->primary, image, length);
  mcu->app = app;
  mcu->state = MCU_RUNNING;
  mcu->announced = true; /* long since started */
  mcu->next_ms = 50;
}

void mcu_model_power_cycle(mcu_model_t *mcu, uint32_t now_ms) {
  mcu->out_length = 0;
  boot(mcu, now_ms);
}

bool mcu_model_runs(const mcu_model_t *mcu, const uint8_t *image, uint32_t length) {
  if (mcu->state != MCU_RUNNING || memcmp(mcu->primary, image, length))
    return false;
  for (uint32_t i = length; i < MCU_PRIMARY_BYTES; ++i)
    if (mcu->primary[i] != 0xFF)
      return false;
  return true;
}

static void reset(mcu_model_t *mcu, uint32_t now) {
  mcu->state = MCU_RESETTING;
  mcu->next_ms = now + 20;
}

/* Section 6: the receiver starts by erasing the flag sector and the staging slot. */
static void receive(mcu_model_t *mcu, uint32_t now) {
  static const char with_cr[] = "result \"read\"\r", without[] = "result \"ready\"";
  say(mcu, mcu->result_with_cr ? with_cr : without, 14);
  mcu->flag = 0xFF;
  memset(mcu->staging, 0xFF, sizeof(mcu->staging));
  ++mcu->staging_erases;
  ++mcu->transfers;
  mcu->state = MCU_RECEIVING;
  mcu->checksum_mode = false;
  mcu->expected = 1;
  mcu->budget = 25;
  mcu->failed_waits = 0;
  mcu->packet_length = 0;
  mcu->cancels = 0;
  say_byte(mcu, 'C');
  mcu->next_ms = now + 500;
}

static void back_to_polling(mcu_model_t *mcu, uint32_t now) {
  mcu->state = MCU_WINDOW; /* the pass counter is not restarted */
  mcu->awaiting_reply = false;
  mcu->next_ms = now + 105;
}

static void failed_wait(mcu_model_t *mcu, uint32_t now) {
  mcu->next_ms = now + 500;
  if (++mcu->failed_waits < 32) {
    say_byte(mcu, mcu->checksum_mode ? NAK : 'C');
    return;
  }
  mcu->failed_waits = 0;
  if (!mcu->checksum_mode) { /* the first time, while still in CRC mode */
    mcu->checksum_mode = true;
    say_byte(mcu, NAK);
    return;
  }
  say(mcu, "\x18\x18\x18", 3);
  back_to_polling(mcu, now);
}

static void packet(mcu_model_t *mcu, uint32_t now) {
  const uint8_t *p = mcu->packet;
  uint16_t crc = 0;
  uint8_t sum = 0;
  for (size_t i = 0; i < 128; ++i) {
    sum = (uint8_t)(sum + p[3 + i]);
    crc ^= (uint16_t)(p[3 + i] << 8);
    for (int bit = 0; bit < 8; ++bit)
      crc = (uint16_t)((crc & 0x8000) ? (crc << 1) ^ 0x1021 : crc << 1);
  }
  bool good = (uint8_t)(p[1] ^ p[2]) == 0xFF &&
              (mcu->checksum_mode ? p[131] == sum : p[131] == (crc >> 8) && p[132] == (uint8_t)crc);
  mcu->next_ms = now + 500;
  if (!good) {
    say_byte(mcu, NAK);
  } else if (p[1] == mcu->expected) {
    if (mcu->write_offset + 128 <= MCU_STAGING_BYTES)
      memcpy(mcu->staging + mcu->write_offset, p + 3, 128);
    mcu->write_offset += 128;
    ++mcu->blocks_written;
    ++mcu->expected;
    mcu->budget = 25;
    mcu->failed_waits = 0;
    say_byte(mcu, ACK);
  } else if (p[1] == (uint8_t)(mcu->expected - 1)) {
    if (--mcu->budget == 0) { /* the 25th repeat */
      say(mcu, "\x18\x18\x18", 3);
      back_to_polling(mcu, now);
      return;
    }
    say_byte(mcu, ACK); /* acknowledged, not written again */
  } else {
    say_byte(mcu, NAK); /* out of sequence: refused for ever */
  }
}

static void receiver_rx(mcu_model_t *mcu, uint8_t byte, uint32_t now) {
  if (mcu->packet_length) {
    mcu->packet[mcu->packet_length++] = byte;
    if (mcu->packet_length == (mcu->checksum_mode ? 132u : 133u)) {
      mcu->packet_length = 0;
      packet(mcu, now);
    }
    return;
  }
  if (byte != CAN)
    mcu->cancels = 0;
  if (byte == SOH) {
    mcu->packet[mcu->packet_length++] = byte;
  } else if (byte == STX) {
    mcu->state = MCU_DEAD; /* section 6: never send it */
  } else if (byte == EOT) {
    mcu->flag = 0;
    say_byte(mcu, ACK);
    reset(mcu, now);
  } else if (byte == CAN) {
    if (++mcu->cancels == 2) {
      say_byte(mcu, ACK);
      back_to_polling(mcu, now);
    }
  } else {
    failed_wait(mcu, now); /* an unexpected byte counts like a timeout */
  }
}

/* Section 5: a reply whose second word starts with update_fw. */
static bool is_offer(const char *line) {
  const char *space = strchr(line, ' ');
  while (space && *space == ' ')
    ++space;
  return space && !strncmp(space, "update_fw", 9);
}

static void line_rx(mcu_model_t *mcu, uint32_t now) {
  mcu->line[mcu->line_length] = 0;
  mcu->line_length = 0;
  if (mcu->state == MCU_RUNNING && !mcu->announced && !strcmp(mcu->line, "ok") &&
      ++mcu->announce_step == 3)
    mcu->announced = true;
  if (!is_offer(mcu->line))
    return;
  ++mcu->offers_seen;
  if (mcu->state == MCU_WINDOW) {
    if (mcu->awaiting_reply)
      receive(mcu, now);
    return;
  }
  if (mcu->app == MCU_APP_ENTERS) {
    say(mcu, "result \"ready\"\r", 15);
    mcu->flag = 1;
    mcu->state = MCU_RESETTING;
    mcu->next_ms = now + 200;
  } else if (mcu->app == MCU_APP_REFUSES) {
    say(mcu, "error\r", 6);
  }
}

void mcu_model_rx(mcu_model_t *mcu, const uint8_t *bytes, size_t size, uint32_t now_ms) {
  for (size_t i = 0; i < size; ++i) {
    if (mcu->state == MCU_RECEIVING) {
      receiver_rx(mcu, bytes[i], now_ms);
    } else if (mcu->state == MCU_RUNNING || mcu->state == MCU_WINDOW) {
      if (bytes[i] == '\r')
        line_rx(mcu, now_ms);
      else if (mcu->line_length + 1 < sizeof(mcu->line))
        mcu->line[mcu->line_length++] = (char)bytes[i];
    }
  }
}

void mcu_model_tick(mcu_model_t *mcu, uint32_t now_ms) {
  if ((int32_t)(now_ms - mcu->next_ms) < 0)
    return;
  switch (mcu->state) {
  case MCU_RESETTING:
    boot(mcu, now_ms);
    break;
  case MCU_RUNNING: /* the application's own poll; its period is this model's choice */
    mcu->next_ms = now_ms + 200;
    if (mcu->announces && !mcu->announced) {
      static const char *const lines[] = {"model zhimi.airpurifier.mb3\r",
                                          "ble_config set 1182 0000\r", "mcu_version 0100\r"};
      ++mcu->announcements;
      say(mcu, lines[mcu->announce_step], strlen(lines[mcu->announce_step]));
    } else if (mcu->app != MCU_APP_SILENT)
      say(mcu, "get_down\r", 9);
    break;
  case MCU_WINDOW:
    if (mcu->awaiting_reply) { /* the 100 ms of a pass are over */
      mcu->awaiting_reply = false;
      mcu->line_length = 0;
      mcu->next_ms = now_ms + 105;
    } else if (mcu->passes == 100) {
      mcu->flag = 0;
      reset(mcu, now_ms);
    } else {
      ++mcu->passes;
      mcu->awaiting_reply = true;
      mcu->next_ms = now_ms + 100;
      say(mcu, "get_down\r", 9);
    }
    break;
  case MCU_RECEIVING:
    mcu->packet_length = 0;
    failed_wait(mcu, now_ms);
    break;
  default:
    break;
  }
}
