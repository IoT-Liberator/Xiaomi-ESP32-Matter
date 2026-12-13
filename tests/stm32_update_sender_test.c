/* The MCU update sender (main/stm32_update_sender.c) against a model of the stock bootloader
 * written from docs/rust-rewrite/STOCK_BOOTLOADER.md (tests/support/stm32_update), with faults
 * on the wire, an ESP32 that disappears, and an MCU that loses power; then the whole way from
 * the MCU image store to the firmware the bootloader starts. A model is not the bootloader:
 * this closes nothing of issue #25 that needs the emulator or a unit. */
#include "stm32_update_sender.h"
#include "stm32_update_store.h"
#include "support/stm32_update/bootloader_model.h"
#include "support/stm32_update/flash_model.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static mcu_model_t mcu;
static uint8_t old_image[0x3000], new_image[0x9A04], third_image[0x2204];

typedef struct {
  const uint8_t *image;
  uint32_t length;
  uint32_t fail_at; /* the source fails from this offset on; 0 = never */
} memory_t;
static bool from_memory(void *context, uint32_t offset, uint8_t *data, size_t size) {
  memory_t *memory = context;
  if (memory->fail_at && offset >= memory->fail_at)
    return false;
  assert(offset + size <= memory->length);
  memcpy(data, memory->image + offset, size);
  return true;
}

/* The wire, with what a test does to it. Transmissions of the sender are counted from 1. */
typedef struct {
  unsigned drop_tx, corrupt_tx; /* this transmission is lost, or one of its bytes is changed */
  unsigned drop_rx;             /* this byte from the MCU during the transfer is lost */
  unsigned esp_gone_after_tx;   /* the ESP32 stops after this transmission */
  uint32_t mcu_power_cut_ms;
  /* Counted. */
  unsigned transmissions, received_in_transfer, offers, cancels, replies;
  bool before_poll, gone;
} wire_t;
static wire_t wire;
static uint32_t now;

static void to_mcu(stm32_update_sender_t *sender, uint8_t *tx, size_t size) {
  (void)sender;
  if (!size)
    return;
  ++wire.transmissions;
  /* Section 8, item 3: blocks of 128 bytes with SOH, never 1024 with STX. */
  if (size == STM32_UPDATE_TX_MAX)
    assert(tx[0] == 0x01 && (uint8_t)(tx[1] ^ tx[2]) == 0xFF);
  else if (size == 15) {
    assert(!memcmp(tx, "down update_fw\r", 15));
    ++wire.offers;
  } else if (size == 2) {
    assert(tx[0] == 0x18 && tx[1] == 0x18);
    ++wire.cancels;
  } else if (size == 3 && !memcmp(tx, "ok\r", 3)) {
    ++wire.replies;
  } else
    assert(size == 1 && tx[0] == 0x04);
  if (wire.transmissions == wire.drop_tx)
    return;
  if (wire.transmissions == wire.corrupt_tx)
    tx[size / 2] ^= 0x20;
  mcu_model_rx(&mcu, tx, size, now);
  if (wire.transmissions == wire.esp_gone_after_tx)
    wire.gone = true;
}

/* Runs both sides until the sender has finished and the MCU has settled, or for `limit_ms`. */
static void run(stm32_update_sender_t *sender, uint32_t limit_ms) {
  uint8_t tx[STM32_UPDATE_TX_MAX];
  size_t tx_size;
  uint32_t end = now + limit_ms, settled = 0;
  for (; now < end; now += 5) {
    if (wire.mcu_power_cut_ms && now >= wire.mcu_power_cut_ms) {
      wire.mcu_power_cut_ms = 0;
      mcu_model_power_cycle(&mcu, now);
    }
    mcu_model_tick(&mcu, now);
    for (unsigned guard = 0; guard < 64; ++guard) {
      uint8_t bytes[sizeof(mcu.out)];
      size_t size = mcu.out_length, used = 0;
      memcpy(bytes, mcu.out, size);
      mcu.out_length = 0;
      if (wire.gone || !sender)
        break;
      if (sender->phase >= STM32_UPDATE_BLOCKS && sender->phase < STM32_UPDATE_SENT)
        for (size_t i = 0; i < size; ++i)
          if (++wire.received_in_transfer == wire.drop_rx) {
            memmove(bytes + i, bytes + i + 1, size - i - 1);
            --size;
            break;
          }
      do {
        used += stm32_update_sender_step(sender, bytes + used, size - used, now, tx, &tx_size);
        to_mcu(sender, tx, tx_size);
      } while (used < size && !wire.gone);
      if (!mcu.out_length)
        break;
    }
    bool finished = !sender || wire.gone || sender->phase >= STM32_UPDATE_SENT;
    if (finished &&
        (mcu.state == MCU_RUNNING || mcu.state == MCU_BRICKED || mcu.state == MCU_DEAD)) {
      if (!settled)
        settled = now + 1000;
      else if (now >= settled)
        return;
    } else
      settled = 0;
  }
}

static void fresh(mcu_app_t app, bool in_window) {
  mcu_model_init(&mcu, old_image, sizeof(old_image), app);
  memset(&wire, 0, sizeof(wire));
  now = 1000;
  if (in_window) { /* as after the hand-over of a firmware that entered the bootloader */
    mcu.flag = 1;
    mcu_model_power_cycle(&mcu, now);
  }
}
static void begin(stm32_update_sender_t *sender, memory_t *memory, const uint8_t *image,
                  uint32_t length) {
  *memory = (memory_t){image, length, 0};
  stm32_update_sender_start(sender, length, from_memory, memory, now);
}
/* The invariant of every scenario: the MCU runs the old or the new firmware, whole. */
static bool runs_old(void) { return mcu_model_runs(&mcu, old_image, sizeof(old_image)); }
static bool runs_new(void) { return mcu_model_runs(&mcu, new_image, sizeof(new_image)); }

static void happy_paths(void) {
  static const uint32_t lengths[] = {0x1004, 0x1080, 0x8000, sizeof(new_image)};
  stm32_update_sender_t sender;
  memory_t memory;
  for (int in_window = 0; in_window < 2; ++in_window)
    for (int with_cr = 0; with_cr < 2; ++with_cr)
      for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); ++i) {
        flash_model_image(new_image, lengths[i], (uint8_t)(0x60 + i));
        fresh(MCU_APP_ENTERS, in_window);
        mcu.result_with_cr = with_cr;
        begin(&sender, &memory, new_image, lengths[i]);
        run(&sender, 240000);
        assert(sender.phase == STM32_UPDATE_SENT && sender.error == STM32_UPDATE_OK);
        assert(stm32_update_sender_started(&sender) && stm32_update_sender_percent(&sender) == 100);
        assert(mcu_model_runs(&mcu, new_image, lengths[i]));
        assert(mcu.installs == 1 && mcu.staging_erases == 1 && mcu.transfers == 1);
        assert(mcu.blocks_written == (lengths[i] + 127) / 128); /* 308 blocks pass 255 */
        assert(wire.offers == (in_window ? 1u : 2u) && !wire.cancels);
      }
  flash_model_image(new_image, sizeof(new_image), 0x63);
}

/* A peer that does not take the offer: nothing but the offer is sent, a bounded number of
 * times, and the MCU keeps running what it ran. */
static void not_accepted(void) {
  static const struct {
    mcu_app_t app;
    stm32_update_error_t error;
    unsigned offers;
  } cases[] = {{MCU_APP_REFUSES, STM32_UPDATE_NOT_ACCEPTED, STM32_UPDATE_OFFERS},
               {MCU_APP_DEAF, STM32_UPDATE_NOT_ACCEPTED, STM32_UPDATE_OFFERS},
               {MCU_APP_SILENT, STM32_UPDATE_NO_POLL, 0}};
  stm32_update_sender_t sender;
  memory_t memory;
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
    fresh(cases[i].app, false);
    begin(&sender, &memory, new_image, sizeof(new_image));
    run(&sender, 120000);
    assert(sender.phase == STM32_UPDATE_STOPPED && sender.error == cases[i].error);
    assert(!stm32_update_sender_started(&sender));
    assert(wire.offers == cases[i].offers && wire.transmissions == cases[i].offers);
    assert(!mcu.staging_erases && !mcu.installs && runs_old());
  }
  /* Bytes that only look like a start: a block request without a result line before it, and a
   * result line that is not complete. */
  uint8_t tx[STM32_UPDATE_TX_MAX];
  size_t tx_size;
  static const char *const lines[] = {"C", "result C", "error\rC", "CCCC\r",
                                      "resultless \"ready\"C"};
  for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); ++i) {
    begin(&sender, &memory, new_image, sizeof(new_image));
    assert(stm32_update_sender_step(&sender, (const uint8_t *)"C\rnoise get_down\r", 17, 0, tx,
                                    &tx_size) == 17);
    assert(tx_size == 15 && sender.phase == STM32_UPDATE_OFFERED);
    for (const char *c = lines[i]; *c; ++c) {
      assert(stm32_update_sender_step(&sender, (const uint8_t *)c, 1, 1, tx, &tx_size) == 1);
      assert(!tx_size && sender.phase == STM32_UPDATE_OFFERED);
    }
  }
  /* Nothing is sent before a poll, whatever arrives. */
  begin(&sender, &memory, new_image, sizeof(new_image));
  static const uint8_t noise[] = {'C',  0x06, 0x15, 0x18, 'r', 'e', 's', 'u', 'l', 't',
                                  '\r', 'C',  'g',  'e',  't', '_', 'd', 'o', 'w', '\r'};
  for (size_t i = 0; i < sizeof(noise); ++i) {
    stm32_update_sender_step(&sender, &noise[i], 1, 2, tx, &tx_size);
    assert(!tx_size && sender.phase == STM32_UPDATE_WAIT_POLL);
  }
}

/* One fault on the wire, at every place of a short transfer. */
static void wire_faults(void) {
  stm32_update_sender_t sender;
  memory_t memory;
  flash_model_image(new_image, 0x1404, 0x70); /* 41 blocks */
  unsigned recovered = 0;
  for (unsigned kind = 0; kind < 3; ++kind)
    for (unsigned at = 1; at <= 44; ++at) {
      fresh(MCU_APP_ENTERS, at & 1);
      mcu.result_with_cr = at & 2;
      wire.drop_tx = kind == 0 ? at : 0;
      wire.corrupt_tx = kind == 1 ? at : 0;
      wire.drop_rx = kind == 2 ? at : 0;
      begin(&sender, &memory, new_image, 0x1404);
      run(&sender, 240000);
      /* Old or new, whole; and when the sender says sent, it is the new one. */
      bool is_new = mcu_model_runs(&mcu, new_image, 0x1404);
      assert(is_new || runs_old());
      if (sender.phase == STM32_UPDATE_SENT) {
        assert(is_new);
        ++recovered;
      } else
        assert(sender.phase == STM32_UPDATE_STOPPED);
      assert(mcu.transfers <= 1);
    }
  /* A lost or damaged block or answer is repaired by the protocol; a lost or damaged offer
   * makes the attempt fail with the old firmware running. */
  assert(recovered >= 3 * 44 - 8);
  flash_model_image(new_image, sizeof(new_image), 0x63);
}

/* The ESP32 restarts in the middle: the bootloader gives up, closes its window and starts the
 * old firmware; the update, repeated, goes through. */
static void esp32_disappears(void) {
  stm32_update_sender_t sender;
  memory_t memory;
  flash_model_image(new_image, 0x1404, 0x71);
  for (unsigned after = 1; after <= 44; after += 3) {
    fresh(MCU_APP_ENTERS, false);
    wire.esp_gone_after_tx = after;
    begin(&sender, &memory, new_image, 0x1404);
    run(&sender, 240000);
    assert(mcu.state == MCU_RUNNING);
    bool is_new = mcu_model_runs(&mcu, new_image, 0x1404);
    /* The image is installed without the end of transmission once every block is in. */
    assert(is_new == (mcu.blocks_written == 41));
    assert(is_new || runs_old());
    /* Later, in a new session of the bootloader. */
    memset(&wire, 0, sizeof(wire));
    unsigned installs = mcu.installs;
    begin(&sender, &memory, third_image, sizeof(third_image));
    run(&sender, 240000);
    assert(sender.phase == STM32_UPDATE_SENT);
    assert(mcu_model_runs(&mcu, third_image, sizeof(third_image)) && mcu.installs == installs + 1);
  }
  flash_model_image(new_image, sizeof(new_image), 0x63);
}

/* The MCU loses power in the middle: its flag still opens the window, which closes on the old
 * firmware; the sender stops by itself; the update, repeated later, goes through. */
static void mcu_loses_power(void) {
  stm32_update_sender_t sender;
  memory_t memory;
  for (uint32_t cut = 1100; cut < 9000; cut += 650) {
    fresh(MCU_APP_ENTERS, false);
    wire.mcu_power_cut_ms = cut;
    begin(&sender, &memory, new_image, sizeof(new_image));
    run(&sender, 400000);
    assert(sender.phase >= STM32_UPDATE_SENT);
    assert(mcu.state == MCU_RUNNING && (runs_old() || runs_new()));
    if (sender.phase == STM32_UPDATE_SENT)
      assert(runs_new());
    memset(&wire, 0, sizeof(wire));
    begin(&sender, &memory, third_image, sizeof(third_image));
    run(&sender, 240000);
    assert(sender.phase == STM32_UPDATE_SENT);
    assert(mcu_model_runs(&mcu, third_image, sizeof(third_image)));
  }
}

/* Why the firmware waits before it tries again: a second transfer in the same session of the
 * bootloader is written behind the first and cannot validate. The old firmware stays. */
static void second_transfer_in_one_session(void) {
  stm32_update_sender_t sender;
  memory_t memory;
  fresh(MCU_APP_ENTERS, true);
  begin(&sender, &memory, new_image, sizeof(new_image));
  memory.fail_at = 0x2000;
  run(&sender, 1000);
  assert(sender.phase == STM32_UPDATE_STOPPED && sender.error == STM32_UPDATE_SOURCE);
  assert(wire.cancels == 1 && stm32_update_sender_started(&sender) && mcu.state == MCU_WINDOW);
  begin(&sender, &memory, new_image, sizeof(new_image));
  run(&sender, 240000);
  assert(sender.phase == STM32_UPDATE_SENT && mcu.transfers == 2);
  assert(!mcu.installs && runs_old());
  /* A new session. */
  begin(&sender, &memory, new_image, sizeof(new_image));
  run(&sender, 240000);
  assert(sender.phase == STM32_UPDATE_SENT && runs_new());
}

static void receiver_cancels_and_time_runs_out(void) {
  stm32_update_sender_t sender;
  memory_t memory;
  uint8_t tx[STM32_UPDATE_TX_MAX];
  size_t tx_size;
  begin(&sender, &memory, new_image, sizeof(new_image));
  stm32_update_sender_step(&sender, (const uint8_t *)"get_down\r", 9, now, tx, &tx_size);
  assert(tx_size == 15);
  stm32_update_sender_step(&sender, (const uint8_t *)"result \"ready\"C", 15, now, tx, &tx_size);
  assert(tx_size == STM32_UPDATE_TX_MAX && sender.phase == STM32_UPDATE_BLOCKS);
  /* A repeated block request is not an answer; a cancel ends the transfer without a reply. */
  stm32_update_sender_step(&sender, (const uint8_t *)"CC", 2, now, tx, &tx_size);
  assert(!tx_size && sender.phase == STM32_UPDATE_BLOCKS && !sender.offset);
  stm32_update_sender_step(&sender, (const uint8_t *)"\x18", 1, now, tx, &tx_size);
  assert(!tx_size && sender.phase == STM32_UPDATE_STOPPED &&
         sender.error == STM32_UPDATE_CANCELLED);
  /* No answer at all: the block is repeated a bounded number of times, then two cancels. */
  begin(&sender, &memory, new_image, sizeof(new_image));
  stm32_update_sender_step(&sender, (const uint8_t *)"get_down\r", 9, now, tx, &tx_size);
  stm32_update_sender_step(&sender, (const uint8_t *)"result \"ready\"C", 15, now, tx, &tx_size);
  unsigned repeats = 0;
  uint32_t clock = now;
  while (sender.phase == STM32_UPDATE_BLOCKS) {
    clock += STM32_UPDATE_REPLY_MS;
    stm32_update_sender_step(&sender, NULL, 0, clock, tx, &tx_size);
    repeats += tx_size == STM32_UPDATE_TX_MAX && tx[1] == 1;
  }
  assert(repeats == STM32_UPDATE_RETRIES && tx_size == 2 && tx[0] == 0x18);
  assert(sender.error == STM32_UPDATE_NO_REPLY);
  /* Refused blocks are bounded in the same way. */
  begin(&sender, &memory, new_image, sizeof(new_image));
  stm32_update_sender_step(&sender, (const uint8_t *)"get_down\r", 9, now, tx, &tx_size);
  stm32_update_sender_step(&sender, (const uint8_t *)"result \"ready\"C", 15, now, tx, &tx_size);
  for (repeats = 0; sender.phase == STM32_UPDATE_BLOCKS; ++repeats)
    stm32_update_sender_step(&sender, (const uint8_t *)"\x15", 1, now, tx, &tx_size);
  assert(repeats == STM32_UPDATE_RETRIES + 1 && sender.error == STM32_UPDATE_NO_REPLY);
  /* The bound is per block: a line that loses one answer for every block still gets through. */
  begin(&sender, &memory, new_image, sizeof(new_image));
  stm32_update_sender_step(&sender, (const uint8_t *)"get_down\r", 9, now, tx, &tx_size);
  stm32_update_sender_step(&sender, (const uint8_t *)"result \"ready\"C", 15, now, tx, &tx_size);
  for (unsigned block = 1; block <= 3 * STM32_UPDATE_RETRIES; ++block) {
    stm32_update_sender_step(&sender, (const uint8_t *)"\x15", 1, now, tx, &tx_size);
    assert(tx_size == STM32_UPDATE_TX_MAX && tx[1] == block);
    stm32_update_sender_step(&sender, (const uint8_t *)"\x06", 1, now, tx, &tx_size);
    assert(tx_size == STM32_UPDATE_TX_MAX && tx[1] == block + 1);
  }
  assert(sender.phase == STM32_UPDATE_BLOCKS && sender.offset == 3 * STM32_UPDATE_RETRIES * 128);
  /* The end of transmission unanswered: every block is in, and the sender says what it knows. */
  flash_model_image(third_image, 0x1004, 3);
  begin(&sender, &memory, third_image, 0x1004);
  stm32_update_sender_step(&sender, (const uint8_t *)"get_down\r", 9, now, tx, &tx_size);
  stm32_update_sender_step(&sender, (const uint8_t *)"result \"ready\"C", 15, now, tx, &tx_size);
  while (sender.phase == STM32_UPDATE_BLOCKS)
    stm32_update_sender_step(&sender, (const uint8_t *)"\x06", 1, now, tx, &tx_size);
  assert(sender.phase == STM32_UPDATE_ENDING && tx_size == 1 && tx[0] == 0x04);
  for (clock = now; sender.phase == STM32_UPDATE_ENDING;) {
    clock += STM32_UPDATE_REPLY_MS;
    stm32_update_sender_step(&sender, NULL, 0, clock, tx, &tx_size);
  }
  assert(sender.error == STM32_UPDATE_NOT_CONFIRMED && stm32_update_sender_started(&sender));
  flash_model_image(third_image, sizeof(third_image), 0x13);
  /* The whole transfer has an end. */
  begin(&sender, &memory, new_image, sizeof(new_image));
  stm32_update_sender_step(&sender, (const uint8_t *)"get_down\r", 9, now, tx, &tx_size);
  stm32_update_sender_step(&sender, (const uint8_t *)"result \"ready\"C", 15, now, tx, &tx_size);
  stm32_update_sender_step(&sender, NULL, 0, now + STM32_UPDATE_TOTAL_MS, tx, &tx_size);
  assert(sender.phase == STM32_UPDATE_STOPPED && sender.error == STM32_UPDATE_TIMEOUT &&
         tx_size == 2);
}

/* From the store to the firmware the bootloader starts, and back. */
static void store_to_mcu(void) {
  static uint8_t app[0x5204], stock[0x4a04];
  stm32_update_sender_t sender;
  stm32_update_kind_t kind;
  uint32_t length, crc;
  uint8_t digest[32], expected[32];
  flash_model_image(app, sizeof(app), 0x51);
  flash_model_image(stock, sizeof(stock), 0x52);
  flash_model_power_on();
  flash_model_random(3);
  /* Nothing stored, or only foreign content: nothing to offer. */
  assert(!stm32_update_store_offer(STM32_UPDATE_APP, true, &length, &crc, digest));
  assert(!stm32_update_store_offer(STM32_UPDATE_STOCK, true, &length, &crc, digest));
  stm32_update_writer_t writer;
  flash_model_sha256(app, sizeof(app), expected);
  assert(stm32_update_store_begin(&writer, STM32_UPDATE_APP, sizeof(app)) &&
         stm32_update_store_append(&writer, app, sizeof(app)) &&
         stm32_update_store_commit(&writer, expected));
  /* This project's firmware is not offered while the way back is not in the store. */
  assert(!stm32_update_store_offer(STM32_UPDATE_APP, false, &length, &crc, digest));
  assert(!stm32_update_store_offer(STM32_UPDATE_EEPROM, true, &length, &crc, digest));
  assert(stm32_update_store_offer(STM32_UPDATE_APP, true, &length, &crc, digest));
  flash_model_sha256(stock, sizeof(stock), digest);
  assert(stm32_update_store_begin(&writer, STM32_UPDATE_STOCK, sizeof(stock)) &&
         stm32_update_store_append(&writer, stock, sizeof(stock)) &&
         stm32_update_store_commit(&writer, digest));
  assert(stm32_update_store_offer(STM32_UPDATE_APP, false, &length, &crc, digest));
  assert(length == sizeof(app) && !memcmp(digest, expected, 32) &&
         crc == flash_model_crc(app + 8, sizeof(app) - 8));

  /* The stock MCU takes this project's firmware from the store. */
  mcu_model_init(&mcu, stock, sizeof(stock), MCU_APP_ENTERS);
  memset(&wire, 0, sizeof(wire));
  now = 1000;
  kind = STM32_UPDATE_APP;
  stm32_update_sender_start(&sender, length, stm32_update_store_source, &kind, now);
  run(&sender, 240000);
  assert(sender.phase == STM32_UPDATE_SENT && mcu_model_runs(&mcu, app, sizeof(app)));
  /* The way back: the stored backup, in the same way. */
  assert(stm32_update_store_offer(STM32_UPDATE_STOCK, false, &length, &crc, digest));
  assert(length == sizeof(stock));
  mcu.flag = 1; /* this project's firmware enters the bootloader after its own hand-over */
  mcu_model_power_cycle(&mcu, now);
  memset(&wire, 0, sizeof(wire));
  kind = STM32_UPDATE_STOCK;
  stm32_update_sender_start(&sender, length, stm32_update_store_source, &kind, now);
  run(&sender, 240000);
  assert(sender.phase == STM32_UPDATE_SENT && mcu_model_runs(&mcu, stock, sizeof(stock)));

  /* A stored image that no longer verifies is not offered: one bit in the content, the header,
   * the marker or the label. With the backup damaged, this project's firmware is not offered
   * either. */
  static const uint32_t places[] = {STM32_UPDATE_APP_OFFSET + 0x1000 + 0x3000,
                                    STM32_UPDATE_APP_OFFSET + 9, STM32_UPDATE_APP_OFFSET + 49, 2,
                                    STM32_UPDATE_STOCK_OFFSET + 0x1000 + 0x40};
  for (size_t i = 0; i < sizeof(places) / sizeof(places[0]); ++i) {
    flash_model[places[i]] ^= 0x04;
    assert(!stm32_update_store_offer(STM32_UPDATE_APP, false, &length, &crc, digest));
    assert(stm32_update_store_offer(STM32_UPDATE_APP, true, &length, &crc, digest) == (i == 4));
    flash_model[places[i]] ^= 0x04;
  }
  assert(stm32_update_store_offer(STM32_UPDATE_APP, false, &length, &crc, digest));
}

/* The power cut of the STM32 sibling's e2e test: the application restarts before or while the
 * UART is the sender's, and announces itself with `model` until answered. Answered `ok`, it
 * polls, and the transfer goes on; the sender reports the restart. */
static void mcu_restarts_and_announces(void) {
  stm32_update_sender_t sender;
  memory_t memory;
  /* Restarted just before the hand-over: model, ble_config set, mcu_version, each repeated until
   * answered, and no poll before. */
  fresh(MCU_APP_ENTERS, false);
  mcu.announces = true;
  mcu.announced = false;
  begin(&sender, &memory, new_image, sizeof(new_image));
  run(&sender, 400000);
  assert(sender.peer_restarted && sender.phase == STM32_UPDATE_SENT && runs_new());
  assert(mcu.announcements >= 3 && wire.replies >= 3);
  /* Power cut at every point of the offer and the window that follows. */
  for (uint32_t cut = 1000; cut < 9000; cut += 250) {
    fresh(MCU_APP_ENTERS, false);
    mcu.announces = true;
    wire.mcu_power_cut_ms = cut;
    begin(&sender, &memory, new_image, sizeof(new_image));
    run(&sender, 400000);
    assert(sender.phase >= STM32_UPDATE_SENT && mcu.state == MCU_RUNNING);
    assert(runs_old() || runs_new());
    if (sender.phase == STM32_UPDATE_SENT)
      assert(runs_new());
  }
}

/* Every line an application sends unprompted gets the MIIO engine's reply; anything else gets
 * nothing. */
static void lines_are_answered(void) {
  static const struct {
    const char *line, *reply;
    bool restart;
  } cases[] = {
      {"model zhimi.airpurifier.mb3\r", "ok\r", true},
      {"ble_config set 1182 0000\r", "ok\r", true},
      {"mcu_version 0100\r", "ok\r", true},
      {"properties_changed 2 2 true\r", "ok\r", false},
      {"event_occured 9 1\r", "ok\r", false},
      {"net\r", "updating\r", false},
      {"time\r", "0\r", false},
      {"time posix\r", "0\r", false},
      {"ble_config dump\r", "", false},
      {"anything_else 1\r", "", false},
      {"error\r", "", false},
  };
  for (size_t c = 0; c < sizeof cases / sizeof cases[0]; ++c) {
    stm32_update_sender_t sender;
    memory_t memory;
    uint8_t tx[STM32_UPDATE_TX_MAX];
    size_t tx_size = 0, used = 0, size = strlen(cases[c].line);
    now = 1000;
    begin(&sender, &memory, new_image, sizeof(new_image));
    char out[32] = "";
    while (used < size) {
      used += stm32_update_sender_step(&sender, (const uint8_t *)cases[c].line + used, size - used,
                                       now, tx, &tx_size);
      if (tx_size)
        memcpy(out, tx, tx_size), out[tx_size] = 0;
    }
    assert(!strcmp(out, cases[c].reply) && sender.peer_restarted == cases[c].restart);
    assert(sender.phase == STM32_UPDATE_WAIT_POLL);
  }
}

/* Polls queued while the image was checked arrive in one read: one offer, not a burst that ends
 * the job before the MCU can answer. A poll a window period later is answered again. */
static void queued_polls(void) {
  static const char polls[] = "get_down\rget_down\rget_down\rget_down\r";
  stm32_update_sender_t sender;
  memory_t memory;
  uint8_t tx[STM32_UPDATE_TX_MAX];
  size_t tx_size = 0, used = 0, size = sizeof(polls) - 1;
  unsigned offers = 0;
  now = 1000;
  begin(&sender, &memory, new_image, sizeof(new_image));
  while (used < size) {
    used += stm32_update_sender_step(&sender, (const uint8_t *)polls + used, size - used, now, tx,
                                     &tx_size);
    offers += tx_size == 15;
  }
  assert(offers == 1 && sender.phase == STM32_UPDATE_OFFERED);
  now += 200;
  used = 0;
  size = strlen("get_down\r");
  while (used < size) {
    used += stm32_update_sender_step(&sender, (const uint8_t *)polls + used, size - used, now, tx,
                                     &tx_size);
    offers += tx_size == 15;
  }
  assert(offers == 2 && sender.phase == STM32_UPDATE_OFFERED);
}

int main(void) {
  flash_model_image(old_image, sizeof(old_image), 0x10);
  flash_model_image(new_image, sizeof(new_image), 0x63);
  flash_model_image(third_image, sizeof(third_image), 0x13);
  happy_paths();
  not_accepted();
  wire_faults();
  esp32_disappears();
  mcu_loses_power();
  mcu_restarts_and_announces();
  lines_are_answered();
  queued_polls();
  second_transfer_in_one_session();
  receiver_cancels_and_time_runs_out();
  store_to_mcu();
  printf("stm32 update sender: ok\n");
  return 0;
}
