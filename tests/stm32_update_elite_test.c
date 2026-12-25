/* The Elite's controller update. Its application takes the file: it stops listening while it
 * erases, says `ready`, wants an `ok`, receives blocks with a CRC, checks the whole file and
 * restarts. A transfer that breaks, or a wrong file, leaves the application from before. */
#include "stm32_update_link.h"
#include "support/stm32_update/flash_model.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* An odd length, so that the last block is a short one. */
#define FILE_BYTES 174797u
#define SIGNED (0x200u + FILE_BYTES)
#define BLOCKS ((FILE_BYTES + 127u) / 128u)
#define AT (5u * (STM32_UPDATE_HEAD_BYTES + 0x38u) - 7u) /* a name across two reads of a scan */
static uint8_t original[FILE_BYTES], ours[SIGNED], scratch[SIGNED];
static uint32_t now;

static void put(uint8_t *p, uint32_t v) {
  for (unsigned i = 0; i < 4; ++i)
    p[i] = (uint8_t)(v >> (8 * i));
}
static void seal(uint8_t *file, uint32_t size) {
  put(file + 4, size - 12u);
  put(file, flash_model_crc(file + 8, size - 12u));
  put(file + size - 4u, flash_model_crc(file, size - 4u));
}
static void make(uint8_t *file, uint8_t marker) {
  for (uint32_t i = 0; i < FILE_BYTES; ++i)
    file[i] = (uint8_t)(marker + i * 11u + (i >> 9));
  put(file + 8, 0x200192F8u);
  put(file + 12, 0x08015EEDu);
  /* The original names a sister model too. */
  memcpy(file + 900, "zhimi.airp.mea1", 15);
  memcpy(file + AT, "zhimi.airp.meb1", 15);
  seal(file, FILE_BYTES);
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
  assert(!stm32_update_store_admit(STM32_UPDATE_APP, original, FILE_BYTES));
  assert(!stm32_update_store_admit(STM32_UPDATE_STOCK, ours, SIGNED));
  assert(!stm32_update_store_admit(STM32_UPDATE_STOCK, original, FILE_BYTES - 1));
  for (uint8_t kind = 0; kind < 8; ++kind) {
    memcpy(scratch, ours, SIGNED);
    scratch[STM32_UPDATE_SIGNED_OFFSET + 6] = kind;
    assert(stm32_update_store_admit(STM32_UPDATE_APP, scratch, SIGNED) == (kind == 2));
  }
  /* Each of the three checks: the length, the CRC of the application, the CRC of all. */
  for (unsigned what = 0; what < 3; ++what) {
    memcpy(scratch, original, FILE_BYTES);
    if (what == 0)
      scratch[4] ^= 1;
    else if (what == 1)
      scratch[0] ^= 1;
    else
      scratch[1000] ^= 1;
    if (what != 2)
      put(scratch + FILE_BYTES - 4, flash_model_crc(scratch, FILE_BYTES - 4));
    assert(!save(STM32_UPDATE_STOCK, scratch, FILE_BYTES));
  }
  /* The name of another model, and the sister's alone. */
  memcpy(scratch, original, FILE_BYTES);
  scratch[AT + 13] = 'a';
  seal(scratch, FILE_BYTES);
  assert(!save(STM32_UPDATE_STOCK, scratch, FILE_BYTES));
  assert(save(STM32_UPDATE_STOCK, original, FILE_BYTES) && save(STM32_UPDATE_APP, ours, SIGNED));
}

static struct {
  enum { APP, ERASE, READY, RECEIVE, CHECK, STARTING } state;
  uint8_t running[FILE_BYTES], staged[BLOCKS * 128];
  uint32_t next, blocks, naks, until;
  uint8_t packet[133];
  size_t have, length, out_length;
  char line[40];
  uint8_t out[256];
  unsigned deaf_after, spoil, fails;
} mcu;
static void say(const void *data, size_t size) {
  assert(mcu.out_length + size <= sizeof mcu.out);
  memcpy(mcu.out + mcu.out_length, data, size);
  mcu.out_length += size;
}
static void start_over(void) {
  mcu.state = STARTING;
  mcu.next = now + 3000;
}
static void tick(void) {
  if ((int32_t)(now - mcu.next) < 0)
    return;
  switch (mcu.state) {
  case APP:
    say("get_down\r", 9);
    mcu.next = now + 200;
    break;
  case ERASE:
    say("result \"ready\"\r", 15);
    mcu.state = READY;
    mcu.next = now + 2000;
    break;
  case READY:
    start_over(); /* no `ok` */
    break;
  case RECEIVE:
    if (++mcu.naks > 20) {
      say("\x18\x18\x18", 3);
      start_over();
      break;
    }
    mcu.have = 0;
    say(mcu.blocks ? "\x15" : "C", 1);
    mcu.next = now + 140;
    break;
  case CHECK:
    if (!memcmp(mcu.staged, ours + 0x200, FILE_BYTES) || !memcmp(mcu.staged, original, FILE_BYTES))
      memcpy(mcu.running, mcu.staged, FILE_BYTES);
    else {
      ++mcu.fails;
      say("mcu_boot fail\r", 14);
    }
    start_over();
    break;
  case STARTING:
    mcu.state = APP;
    mcu.next = now + 200;
    say("model zhimi.airp.meb1\r", 22);
    break;
  }
}
static void receive(uint8_t byte) {
  if (mcu.state == APP || mcu.state == READY) {
    if (byte != '\r') {
      assert(mcu.length < sizeof mcu.line - 1);
      mcu.line[mcu.length++] = (char)byte;
      return;
    }
    mcu.line[mcu.length] = 0;
    mcu.length = 0;
    if (mcu.state == APP && !strcmp(mcu.line, "down update_fw")) {
      mcu.state = ERASE;
      mcu.next = now + 4000;
    } else if (mcu.state == READY && !strcmp(mcu.line, "ok")) {
      mcu.state = RECEIVE;
      mcu.blocks = mcu.naks = 0;
      mcu.have = 0;
      mcu.next = now + 1;
    }
    return;
  }
  if (mcu.state != RECEIVE)
    return; /* it does not listen */
  if (!mcu.have && byte == 0x04) {
    assert(mcu.blocks == BLOCKS);
    say("\x06", 1);
    mcu.state = CHECK;
    mcu.next = now + 300;
    return;
  }
  mcu.packet[mcu.have++] = byte;
  mcu.next = now + 140;
  if (mcu.have < 133)
    return;
  mcu.have = 0;
  if (mcu.deaf_after && mcu.blocks >= mcu.deaf_after)
    return; /* the line breaks */
  assert(mcu.packet[0] == 1 && (mcu.packet[1] ^ mcu.packet[2]) == 0xFF);
  assert(mcu.packet[1] == (uint8_t)(mcu.blocks + 1) && mcu.blocks < BLOCKS);
  memcpy(mcu.staged + 128u * mcu.blocks++, mcu.packet + 3, 128);
  if (mcu.spoil && mcu.blocks == mcu.spoil)
    mcu.staged[128u * mcu.blocks - 1] ^= 1; /* wrong in its flash */
  mcu.naks = 0;
  say("\x06", 1);
}
static int to_mcu(const void *data, size_t size) {
  for (size_t i = 0; i < size; ++i)
    receive(((const uint8_t *)data)[i]);
  return 1;
}
static stm32_update_link_t link_state;
static void attempt(stm32_update_kind_t kind) {
  static stm32_update_kind_t source_kind;
  source_kind = kind;
  assert(stm32_update_link_describe(&link_state, kind, false, &link_state.begin));
  assert(link_state.begin.sent == FILE_BYTES);
  link_state.source = stm32_update_store_source;
  link_state.context = &source_kind;
  stm32_update_link_prepare(&link_state, now);
  for (uint32_t end = now + 400000; now < end; ++now) {
    uint8_t rx[sizeof mcu.out];
    tick();
    size_t n = mcu.out_length;
    memcpy(rx, mcu.out, n);
    mcu.out_length = 0;
    if (stm32_update_link_turn(&link_state, rx, n, now, to_mcu))
      return;
  }
  assert(!"the sender never ends");
}
static void settle(void) {
  for (uint32_t end = now + 8000; now < end; ++now) {
    tick();
    mcu.out_length = 0;
  }
  assert(mcu.state == APP);
}
static bool sent(void) { return link_state.sender.phase == STM32_UPDATE_SENT; }
static void transfers(void) {
  memcpy(mcu.running, original, FILE_BYTES);
  attempt(STM32_UPDATE_APP);
  settle();
  assert(sent() && !memcmp(mcu.running, ours + 0x200, FILE_BYTES));
  attempt(STM32_UPDATE_STOCK);
  settle();
  assert(sent() && !memcmp(mcu.running, original, FILE_BYTES));
  /* The line breaks at the start, in the middle and near the end: the old application goes on, and
   * the next attempt works. */
  for (unsigned at = 1; at < BLOCKS; at += BLOCKS / 3) {
    mcu.deaf_after = at;
    attempt(STM32_UPDATE_APP);
    settle();
    assert(!sent() && stm32_update_sender_started(&link_state.sender));
    assert(!memcmp(mcu.running, original, FILE_BYTES));
  }
  mcu.deaf_after = 0;
  /* Received wrong: acknowledged, then refused. */
  mcu.spoil = 100;
  attempt(STM32_UPDATE_APP);
  settle();
  assert(sent() && mcu.fails == 1 && !memcmp(mcu.running, original, FILE_BYTES));
  mcu.spoil = 0;
  attempt(STM32_UPDATE_APP);
  settle();
  assert(sent() && !memcmp(mcu.running, ours + 0x200, FILE_BYTES));
}
static void verdicts(void) {
  stm32_update_mcu_t seen = {.miio_ready = true, .ext = MIOT_EXT_ARMED};
  /* That it answers again says nothing: the application from before does so too. */
  assert(stm32_update_link_observe(&link_state, &seen) == STM32_UPDATE_BOOT_OBSERVED);
  strcpy(seen.version, "1.2.3+00000004");
  assert(stm32_update_link_observe(&link_state, &seen) == STM32_UPDATE_BOOT_CONFIRMED);
  link_state.boot = STM32_UPDATE_BOOT_WAITING;
  strcpy(seen.version, "1.2.2+00000004");
  assert(stm32_update_link_observe(&link_state, &seen) == STM32_UPDATE_BOOT_MISMATCH);
  /* The same version was running before, and it said that the file was wrong. */
  link_state.boot = STM32_UPDATE_BOOT_WAITING;
  strcpy(seen.version, "1.2.3+00000004");
  seen.refused = true;
  assert(stm32_update_link_observe(&link_state, &seen) == STM32_UPDATE_BOOT_MISMATCH);
}

int main(int argc, char **argv) {
#if PURIFIER_UNIFIED
  purifier_id = PURIFIER_ID_MEB1;
#endif
  assert(PURIFIER_MEB1 && !PURIFIER_RAW_LOADER);
  make(original, 0x20);
  make(ours + 0x200, 0x70);
  put(ours + 4, SIGNED);
  flash_model_sign(ours, SIGNED, FLASH_MODEL_TRUSTED_KEY);
  images();
  transfers();
  verdicts();
  if (argc == 3) { /* a file of tools/sign-mcu-image.py and its public key in hex */
    static uint8_t image[STM32_UPDATE_ZA1_IMAGE_MAX];
    uint8_t key[65];
    for (unsigned i = 0; i < 65; ++i)
      assert(sscanf(argv[2] + 2 * i, "%2hhx", &key[i]) == 1);
    FILE *file = fopen(argv[1], "rb");
    assert(file);
    size_t size = fread(image, 1, sizeof image, file);
    fclose(file);
    flash_model_trust(key);
    assert(save(STM32_UPDATE_APP, image, (uint32_t)size));
  }
  puts("stm32_update_elite: images, transfers, broken lines, a refused file and verdicts pass");
}
