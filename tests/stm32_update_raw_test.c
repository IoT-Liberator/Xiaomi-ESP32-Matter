/* The controller update of 4, 4 Pro and Smartmi (TEST_ID): the store with its transfer file, the
 * sender as the original ESP32 firmware behaves, and a bootloader that writes over the application
 * in place. The model takes nothing for granted: length, padding, the `ok` line and the order of
 * the blocks are checked. */
#include "stm32_update_link.h"
#include "support/stm32_update/flash_model.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#if TEST_ID == PURIFIER_ID_ZA1
#define FILE_BYTES 236695u
#define RESET 0x0803B53Du
#else
#define FILE_BYTES 227330u
#define RESET 0x080333A5u
#endif
#define SENT (FILE_BYTES - 4u)
#define BLOCKS ((SENT + 127u) / 128u)
#define SIGNED (0x200u + FILE_BYTES)
static uint8_t original[FILE_BYTES], ours[SIGNED], scratch[SIGNED];
static uint32_t now;

static void put(uint8_t *p, uint32_t v) {
  for (unsigned i = 0; i < 4; ++i)
    p[i] = (uint8_t)(v >> (8 * i));
}
static void seal(uint8_t *file) {
  uint8_t sum = 0, xor = 0;
  for (uint32_t i = 0; i < FILE_BYTES - 6; ++i) {
    sum = (uint8_t)(sum + file[i]);
    xor ^= file[i];
  }
  file[FILE_BYTES - 6] = sum;
  file[FILE_BYTES - 5] = xor;
  put(file + SENT, flash_model_crc(file, SENT));
}
/* An original file names its model somewhere in the application, here across two reads of a scan.
 */
static const char *purifier_model;
static void name(uint8_t *file, const char *model) {
  memcpy(file + 5u * (STM32_UPDATE_HEAD_BYTES + 0x38u) - 7u, model, strlen(model));
}
static void make(uint8_t *file, uint8_t marker) {
  for (uint32_t i = 0; i < FILE_BYTES; ++i)
    file[i] = (uint8_t)(marker + i * 11u + (i >> 9));
  put(file, 0x20000930u);
  put(file + 4, RESET);
  name(file, purifier_model);
  seal(file);
}
static bool save(stm32_update_kind_t kind, const uint8_t *data, uint32_t length) {
  stm32_update_writer_t writer;
  uint8_t digest[32];
  flash_model_sha256(data, length, digest);
  return stm32_update_store_admit(kind, data, length) &&
         stm32_update_store_begin(&writer, kind, length) &&
         stm32_update_store_append(&writer, data, length) &&
         stm32_update_store_commit(&writer, digest);
}

static void images(void) {
  flash_model_power_on();
  flash_model_random(3);
  assert(save(STM32_UPDATE_STOCK, original, FILE_BYTES) && save(STM32_UPDATE_APP, ours, SIGNED));
  /* Each slot takes its own form only. */
  assert(!stm32_update_store_admit(STM32_UPDATE_APP, original, FILE_BYTES));
  assert(!stm32_update_store_admit(STM32_UPDATE_STOCK, ours, SIGNED));
  assert(!stm32_update_store_admit(STM32_UPDATE_STOCK, original, FILE_BYTES - 4));
  /* An image signed for another purifier is refused although its key is right. */
  assert(ours[STM32_UPDATE_SIGNED_OFFSET + 6] == TEST_ID);
  for (uint8_t kind = 0; kind < 8; ++kind) {
    memcpy(scratch, ours, SIGNED);
    scratch[STM32_UPDATE_SIGNED_OFFSET + 6] = kind;
    assert(stm32_update_store_admit(STM32_UPDATE_APP, scratch, SIGNED) == (kind == TEST_ID));
  }
  /* An original file has no such mark. It has to name this model: those of 4 and 4 Pro are alike in
   * length, address and checks. */
  for (unsigned i = 0; i < 4; ++i) {
    static const char *const names[] = {"zhimi.airp.mb5", "zhimi.airp.vb4", "zhimi.airpurifier.za1",
                                        "zhimi.airp.xxx"};
    memcpy(scratch, original, FILE_BYTES);
    memset(scratch + 5u * (STM32_UPDATE_HEAD_BYTES + 0x38u) - 7u, 0x55, 24);
    name(scratch, names[i]);
    seal(scratch);
    assert(save(STM32_UPDATE_STOCK, scratch, FILE_BYTES) == !strcmp(names[i], purifier_model));
  }
  memcpy(scratch, ours, SIGNED);
  flash_model_sign(scratch, SIGNED, FLASH_MODEL_OTHER_KEY);
  assert(!stm32_update_store_admit(STM32_UPDATE_APP, scratch, SIGNED));
  /* A signed file whose own checks are wrong is not stored: the bootloader would refuse it after
   * it erased the application. */
  for (unsigned back = 1; back <= 6; back += 5) {
    memcpy(scratch, ours, SIGNED);
    scratch[SIGNED - back] ^= 1;
    flash_model_sign(scratch, SIGNED, FLASH_MODEL_TRUSTED_KEY);
    assert(!save(STM32_UPDATE_APP, scratch, SIGNED));
  }
  memcpy(scratch, original, FILE_BYTES);
  scratch[1000] ^= 0x10;
  assert(!save(STM32_UPDATE_STOCK, scratch, FILE_BYTES));
  assert(save(STM32_UPDATE_STOCK, original, FILE_BYTES) && save(STM32_UPDATE_APP, ours, SIGNED));
}

static void records(void) {
  stm32_update_kind_t kind;
  uint8_t digest[32], wrong[32] = {1};
  assert(!stm32_update_store_pending_recorded() && !stm32_update_store_pending(&kind) &&
         stm32_update_store_pending_clear());
  assert(stm32_update_store_verify(STM32_UPDATE_APP, NULL, digest));
  assert(stm32_update_store_pending_set(STM32_UPDATE_APP, digest));
  assert(stm32_update_store_pending(&kind) && kind == STM32_UPDATE_APP);
  unsigned erased = flash_model_state.erased_sectors;
  assert(stm32_update_store_pending_set(STM32_UPDATE_APP, digest)); /* a retry writes nothing */
  assert(flash_model_state.erased_sectors == erased);
  assert(stm32_update_store_pending_set(STM32_UPDATE_APP, wrong) &&
         !stm32_update_store_pending(&kind)); /* the image is another one */
  /* Power fails inside each operation of a set: the record is whole or absent. */
  for (unsigned at = 1; at <= 2; ++at) {
    assert(stm32_update_store_pending_clear() || at);
    flash_model_state.operations = 0;
    flash_model_state.fail_at = at;
    assert(!stm32_update_store_pending_set(STM32_UPDATE_APP, digest));
    flash_model_power_on();
    flash_model_state.fail_at = 0;
    if (stm32_update_store_pending(&kind))
      assert(kind == STM32_UPDATE_APP);
  }
  assert(stm32_update_store_pending_set(STM32_UPDATE_APP, digest));
  assert(stm32_update_store_pending_clear() && !stm32_update_store_pending(&kind));
}

/* The controller. */
static struct {
  enum { APP, RESTART, WINDOW, READY, RECEIVE, SILENT } state;
  uint8_t flash[BLOCKS * 128 + 128];
  bool whole, by_sum;
  uint32_t next, waits, blocks, at;
  uint8_t packet[133];
  size_t have;
  char line[40];
  size_t length;
  uint8_t out[256];
  size_t out_length;
  unsigned oks, offers, lost_ack, dead_block, busy;
  uint32_t lingers, leaves; /* it takes the offer and goes on polling for so long */
} mcu;
static void say(const void *data, size_t size) {
  assert(mcu.out_length + size <= sizeof mcu.out);
  memcpy(mcu.out + mcu.out_length, data, size);
  mcu.out_length += size;
}
static void window(void) {
  mcu.state = WINDOW;
  mcu.next = now + 200;
  mcu.blocks = mcu.waits = 0;
  mcu.have = mcu.length = 0;
}
static bool runs(const uint8_t *file) { return mcu.whole && !memcmp(mcu.flash, file, SENT); }
static void tick(void) {
  if (mcu.leaves && (int32_t)(now - mcu.leaves) >= 0) {
    mcu.leaves = 0;
    window();
  }
  if ((int32_t)(now - mcu.next) < 0)
    return;
  if (mcu.state == RESTART)
    window();
  else if (mcu.state == APP || mcu.state == WINDOW) {
    say("get_down\r", 9);
    mcu.next = now + 200;
  } else if (mcu.state == RECEIVE && !mcu.have) {
    if (++mcu.waits > 32) {
      say("\x18\x18\x18", 3);
      window();
      return;
    }
    if (!mcu.blocks)
      say(mcu.by_sum ? "\x15" : "C", 1);
    mcu.next = now + 500;
  } else if (mcu.state == RECEIVE) {
    mcu.have = 0; /* a block cut short */
    say("\x15", 1);
    mcu.next = now + 500;
  }
}
static void receive(uint8_t byte) {
  if (mcu.state == RESTART || mcu.state == SILENT)
    return;
  if (mcu.state != RECEIVE) {
    if (byte != '\r') {
      assert(mcu.length < sizeof mcu.line - 1);
      mcu.line[mcu.length++] = (char)byte;
      return;
    }
    mcu.line[mcu.length] = 0;
    mcu.length = 0;
    if (!strcmp(mcu.line, "down update_fw")) {
      ++mcu.offers;
      if (mcu.state == APP && mcu.lingers) {
        if (!mcu.leaves)
          mcu.leaves = now + mcu.lingers;
      } else if (mcu.state == APP) { /* no answer: a mark, then a reset */
        mcu.state = RESTART;
        mcu.next = now + 1200;
      } else if (mcu.busy) {
        --mcu.busy;
        say("result \"busy\"\r", 14);
      } else {
        say("result \"ready\"\r", 15);
        mcu.state = READY;
      }
    } else if (!strcmp(mcu.line, "ok") && mcu.state == READY) {
      ++mcu.oks;
      mcu.state = RECEIVE;
      mcu.whole = false; /* in place: from here on there is no application */
      memset(mcu.flash, 0xFF, sizeof mcu.flash);
      mcu.next = now + 300;
    }
    return;
  }
  if (!mcu.have && byte == 0x18)
    return window();
  if (!mcu.have && byte == 0x04) {
    uint8_t sum = 0, xor = 0;
    assert(mcu.blocks == BLOCKS);
    for (uint32_t i = 0; i < SENT - 2; ++i) {
      sum = (uint8_t)(sum + mcu.flash[i]);
      xor ^= mcu.flash[i];
    }
    mcu.whole = sum == mcu.flash[SENT - 2] && xor == mcu.flash[SENT - 1];
    assert(mcu.whole && mcu.flash[SENT] == 0x1A && mcu.flash[SENT + 1] == 0xFF);
    say("\x06", 1);
    mcu.state = APP;
    mcu.next = now + 1500;
    return;
  }
  mcu.packet[mcu.have++] = byte;
  mcu.next = now + 500;
  if (mcu.have < (mcu.by_sum ? 132u : 133u))
    return;
  mcu.have = 0;
  uint8_t number = mcu.packet[1];
  assert(mcu.packet[0] == 0x01 && (number ^ mcu.packet[2]) == 0xFF);
  if (mcu.dead_block && mcu.blocks == mcu.dead_block) {
    mcu.state = SILENT;
    return;
  }
  if (number == (uint8_t)mcu.blocks) { /* our acknowledgement was lost */
    say("\x06", 1);
    return;
  }
  assert(number == (uint8_t)(mcu.blocks + 1) && mcu.blocks < BLOCKS);
  memcpy(mcu.flash + 128u * mcu.blocks++, mcu.packet + 3, 128);
  mcu.waits = 0;
  if (mcu.lost_ack && mcu.blocks == mcu.lost_ack) {
    mcu.lost_ack = 0;
    return;
  }
  say("\x06", 1);
}

static stm32_update_link_t link_state;
static unsigned cut_after; /* the ESP32 stops after this many writes */
static int to_mcu(const void *data, size_t size) {
  if (cut_after && !--cut_after)
    return 0;
  for (size_t i = 0; i < size; ++i)
    receive(((const uint8_t *)data)[i]);
  return 1;
}
/* One attempt, as main/stm32_update_job.cpp makes it. False when the ESP32 loses power. */
static bool attempt(stm32_update_kind_t kind) {
  static stm32_update_kind_t source_kind;
  bool cut = cut_after != 0;
  source_kind = kind;
  assert(stm32_update_link_describe(&link_state, kind, false, &link_state.begin));
  assert(link_state.begin.sent == SENT);
  assert(stm32_update_store_pending_set(kind, link_state.begin.sha256));
  link_state.source = stm32_update_store_source;
  link_state.context = &source_kind;
  stm32_update_link_prepare(&link_state, now);
  for (uint32_t end = now + 400000; now < end; ++now) {
    uint8_t rx[sizeof mcu.out];
    tick();
    size_t n = mcu.out_length;
    memcpy(rx, mcu.out, n);
    mcu.out_length = 0;
    bool done = stm32_update_link_turn(&link_state, rx, n, now, to_mcu);
    if (cut && !cut_after)
      return false;
    if (done)
      return true;
  }
  assert(!"the sender never ends");
  return false;
}
static void start_app(const uint8_t *file) {
  memset(&mcu, 0, sizeof mcu);
  memset(mcu.flash, 0xFF, sizeof mcu.flash);
  memcpy(mcu.flash, file, SENT);
  mcu.whole = true;
  mcu.next = now + 200;
}
static bool sent(void) { return link_state.sender.phase == STM32_UPDATE_SENT; }

static void transfers(void) {
  stm32_update_kind_t kind;
  start_app(original);
  assert(attempt(STM32_UPDATE_APP) && sent() && runs(ours + 0x200));
  assert(mcu.oks == 1 && mcu.offers == 2); /* the application, then the bootloader */
  assert(attempt(STM32_UPDATE_STOCK) && sent() && runs(original)); /* the way back */
  /* The original Smartmi application restarts 2.2 s after the offer. */
  start_app(original);
  mcu.lingers = 2200;
  assert(attempt(STM32_UPDATE_APP) && sent() && runs(ours + 0x200));
  assert(mcu.oks == 1 && mcu.offers == 4);
  /* One that never restarts: a bounded number of offers, and nothing has changed. */
  start_app(original);
  mcu.lingers = 1000000;
  assert(attempt(STM32_UPDATE_APP) && !sent() && !stm32_update_sender_started(&link_state.sender));
  assert(mcu.offers == 6 && runs(original));
  start_app(original);
  mcu.by_sum = true;
  assert(attempt(STM32_UPDATE_APP) && sent() && runs(ours + 0x200));
  start_app(original);
  mcu.lost_ack = 700;
  assert(attempt(STM32_UPDATE_APP) && sent() && runs(ours + 0x200));
  start_app(original);
  mcu.busy = 1;
  for (unsigned i = 0; !attempt(STM32_UPDATE_APP) || !sent(); ++i)
    assert(i < 4);
  assert(runs(ours + 0x200));

  /* The ESP32 loses power at many points. The record is there afterwards, and a later attempt
   * finds whatever polls and completes. */
  for (unsigned at = 1; at < 1800; at += at < 8 ? 1 : 211) {
    start_app(original);
    assert(stm32_update_store_pending_clear());
    cut_after = at;
    assert(!attempt(STM32_UPDATE_APP));
    assert(stm32_update_store_pending(&kind) && kind == STM32_UPDATE_APP);
    for (uint32_t end = now + 3000; now < end; ++now) { /* it starts again */
      tick();
      mcu.out_length = 0;
    }
    for (unsigned i = 0; !attempt(kind) || !sent(); ++i) {
      assert(i < 4 && stm32_update_store_pending(&kind));
      now += 90000; /* not_before: the old session ends */
      window();
    }
    assert(runs(ours + 0x200) && stm32_update_store_pending_clear());
  }
  /* The controller dies in the middle, then both are powered again. */
  start_app(original);
  mcu.dead_block = 900;
  assert(attempt(STM32_UPDATE_APP) && !sent() && stm32_update_sender_started(&link_state.sender));
  assert(!mcu.whole && stm32_update_store_pending(&kind));
  mcu.dead_block = 0;
  window();
  assert(attempt(kind) && sent() && runs(ours + 0x200));
}

static void verdicts(void) {
  stm32_update_mcu_t seen = {.miio_ready = true, .ext = MIOT_EXT_ARMED};
  assert(stm32_update_link_observe(&link_state, &seen) == STM32_UPDATE_BOOT_OBSERVED);
  strcpy(seen.version, "1.2.3+00000004");
  assert(stm32_update_link_observe(&link_state, &seen) == STM32_UPDATE_BOOT_CONFIRMED);
  link_state.boot = STM32_UPDATE_BOOT_WAITING;
  strcpy(seen.version, "1.2.2+00000004");
  assert(stm32_update_link_observe(&link_state, &seen) == STM32_UPDATE_BOOT_MISMATCH);
}

int main(int argc, char **argv) {
#if PURIFIER_UNIFIED
  purifier_id = TEST_ID;
#endif
  purifier_model = MIOT_PRODUCT_MODEL;
  assert(purifier_id == TEST_ID && FILE_BYTES == STM32_UPDATE_RAW_BYTES &&
         SENT == STM32_UPDATE_RAW_SENT);
  make(original, 0x20);
  make(ours + 0x200, 0x70);
  put(ours + 4, SIGNED);
  flash_model_sign(ours, SIGNED, FLASH_MODEL_TRUSTED_KEY);
  images();
  records();
  transfers();
  verdicts();
  if (argc == 3) { /* a file of tools/sign-mcu-image.py and its public key in hex */
    uint8_t key[65];
    for (unsigned i = 0; i < 65; ++i)
      assert(sscanf(argv[2] + 2 * i, "%2hhx", &key[i]) == 1);
    FILE *file = fopen(argv[1], "rb");
    assert(file && fread(scratch, 1, SIGNED, file) == SIGNED && fgetc(file) == EOF);
    fclose(file);
    flash_model_trust(key);
    assert(save(STM32_UPDATE_APP, scratch, SIGNED));
  }
  printf("stm32_update_raw %s: images, record, transfers, power cuts and verdicts pass\n",
         purifier_model);
}
