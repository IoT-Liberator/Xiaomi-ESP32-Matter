/* The MCU image store (main/stm32_update_store.c) on a model of NOR flash that loses power inside
 * any write and any sector erase (tests/support/stm32_update/flash_model.c). */
#include "stm32_update_store.h"
#include "support/stm32_update/flash_model.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define KINDS 3
static const stm32_update_kind_t kinds[KINDS] = {STM32_UPDATE_APP, STM32_UPDATE_STOCK,
                                                 STM32_UPDATE_EEPROM};
static uint8_t scratch[STM32_UPDATE_3H_IMAGE_MAX];

/* The slot verifies and holds exactly this content. */
static bool present(stm32_update_kind_t kind, const uint8_t *content, uint32_t length) {
  uint32_t stored = 0;
  uint8_t digest[32], expected[32];
  if (!stm32_update_store_verify(kind, &stored, digest))
    return false;
  flash_model_sha256(content, length, expected);
  if (stored != length || memcmp(digest, expected, 32))
    return false;
  assert(stm32_update_store_read(kind, 0, scratch, length) && !memcmp(scratch, content, length));
  return true;
}
static bool absent(stm32_update_kind_t kind) {
  uint32_t length = 77;
  uint8_t digest[32] = {0};
  bool gone = !stm32_update_store_verify(kind, &length, digest);
  assert(!gone || length == 77); /* nothing is reported about an absent slot */
  return gone;
}
/* Returns at the first step that fails, as the firmware does. */
static bool store(stm32_update_kind_t kind, const uint8_t *content, uint32_t length, size_t chunk) {
  stm32_update_writer_t writer;
  uint8_t digest[32];
  bool ok = true;
  flash_model_sha256(content, length, digest);
  if (!stm32_update_store_begin(&writer, kind, length))
    return false;
  for (uint32_t offset = 0; ok && offset < length; offset += chunk) {
    size_t part = length - offset < chunk ? length - offset : chunk;
    ok = stm32_update_store_append(&writer, content + offset, part);
  }
  return stm32_update_store_commit(&writer, ok ? digest : NULL);
}

static void empty_and_foreign(void) {
  /* Erased flash, and flash full of anything: no slot, and looking changes nothing. */
  flash_model_power_on();
  for (unsigned round = 0; round < 6; ++round) {
    if (round == 0)
      flash_model_fill(0xFF);
    else if (round == 1)
      flash_model_fill(0x00);
    else
      flash_model_random(round);
    flash_model_state.writes = flash_model_state.erased_sectors = 0;
    for (int k = 0; k < KINDS; ++k)
      assert(absent(kinds[k]));
    assert(!flash_model_state.writes && !flash_model_state.erased_sectors);
  }
  /* A partition some other firmware filled with exactly what this store would write, short of
   * the label: still nothing. With the label but a slot of another kind in the place: nothing. */
  static uint8_t image[0x2000], other[0x2000];
  flash_model_fill(0xFF);
  flash_model_image(image, sizeof(image), 1);
  assert(store(STM32_UPDATE_APP, image, sizeof(image), 256) &&
         present(STM32_UPDATE_APP, image, sizeof(image)));
  memcpy(other, flash_model + STM32_UPDATE_APP_OFFSET, sizeof(other));
  memset(flash_model, 0xFF, 8);
  assert(absent(STM32_UPDATE_APP));
  flash_model_fill(0xFF);
  assert(store(STM32_UPDATE_EEPROM, image, STM32_UPDATE_EEPROM_BYTES, 256));
  memcpy(flash_model + STM32_UPDATE_3H_STOCK_OFFSET, other, 0x1000);
  memcpy(flash_model + STM32_UPDATE_3H_STOCK_OFFSET + 0x1000, image, sizeof(image));
  assert(absent(STM32_UPDATE_STOCK)); /* an application header in the stock slot */
  assert(present(STM32_UPDATE_EEPROM, image, STM32_UPDATE_EEPROM_BYTES));

  /* The first write to a partition that is not this store's erases all of it, once. */
  flash_model_random(99);
  flash_model_state.erased_sectors = 0;
  assert(store(STM32_UPDATE_STOCK, image, sizeof(image), 1024));
  assert(flash_model_state.erased_sectors == 256 + 1 + 2);
  for (uint32_t i = 8; i < FLASH_MODEL_BYTES; ++i)
    if (i < STM32_UPDATE_3H_STOCK_OFFSET ||
        i >= STM32_UPDATE_3H_STOCK_OFFSET + 0x1000 + sizeof(image))
      assert(flash_model[i] == 0xFF);
  assert(present(STM32_UPDATE_STOCK, image, sizeof(image)) && absent(STM32_UPDATE_APP) &&
         absent(STM32_UPDATE_EEPROM));
  flash_model_state.erased_sectors = 0;
  assert(store(STM32_UPDATE_APP, image, sizeof(image), 1024));
  assert(flash_model_state.erased_sectors == 1 + 2); /* its own header and content, nothing else */
  assert(present(STM32_UPDATE_STOCK, image, sizeof(image)));
}

static void three_slots(void) {
  static uint8_t app[STM32_UPDATE_3H_IMAGE_MAX], stock[0x32204], eeprom[STM32_UPDATE_EEPROM_BYTES];
  flash_model_power_on();
  flash_model_random(5);
  flash_model_image(app, sizeof(app), 0x11); /* the largest image the MCU's slot takes */
  flash_model_image(stock, sizeof(stock), 0x22);
  for (size_t i = 0; i < sizeof(eeprom); ++i)
    eeprom[i] = (uint8_t)(i * 13);
  assert(store(STM32_UPDATE_APP, app, sizeof(app), 1024));
  assert(store(STM32_UPDATE_STOCK, stock, sizeof(stock), 1000));
  assert(store(STM32_UPDATE_EEPROM, eeprom, sizeof(eeprom), 128));
  assert(present(STM32_UPDATE_APP, app, sizeof(app)));
  assert(present(STM32_UPDATE_STOCK, stock, sizeof(stock)));
  assert(present(STM32_UPDATE_EEPROM, eeprom, sizeof(eeprom)));
  /* Nothing is written past the end of the store. */
  for (uint32_t i = STM32_UPDATE_3H_STORE_END; i < FLASH_MODEL_BYTES; ++i)
    assert(flash_model[i] == 0xFF);
  /* Replacing one slot leaves the two others as they are. */
  flash_model_image(app, 0x1004, 0x33);
  assert(store(STM32_UPDATE_APP, app, 0x1004, 1024) && present(STM32_UPDATE_APP, app, 0x1004));
  assert(present(STM32_UPDATE_STOCK, stock, sizeof(stock)));
  assert(present(STM32_UPDATE_EEPROM, eeprom, sizeof(eeprom)));
  /* A single changed bit anywhere in a slot makes it absent, and only it. */
  static const uint32_t places[] = {STM32_UPDATE_3H_STOCK_OFFSET,          /* magic */
                                    STM32_UPDATE_3H_STOCK_OFFSET + 6,      /* kind */
                                    STM32_UPDATE_3H_STOCK_OFFSET + 8,      /* length */
                                    STM32_UPDATE_3H_STOCK_OFFSET + 20,     /* digest */
                                    STM32_UPDATE_3H_STOCK_OFFSET + 44,     /* header CRC */
                                    STM32_UPDATE_3H_STOCK_OFFSET + 48,     /* commit marker */
                                    STM32_UPDATE_3H_STOCK_OFFSET + 0x1000, /* first byte */
                                    STM32_UPDATE_3H_STOCK_OFFSET + 0x1000 + 0x209,
                                    STM32_UPDATE_3H_STOCK_OFFSET + 0x1000 + sizeof(stock) - 1};
  for (size_t i = 0; i < sizeof(places) / sizeof(places[0]); ++i)
    for (int bit = 0; bit < 8; ++bit) {
      flash_model[places[i]] ^= (uint8_t)(1u << bit);
      assert(absent(STM32_UPDATE_STOCK));
      flash_model[places[i]] ^= (uint8_t)(1u << bit);
    }
  assert(present(STM32_UPDATE_STOCK, stock, sizeof(stock)));
  assert(present(STM32_UPDATE_APP, app, 0x1004));
  /* The label gone: no slot. */
  flash_model[0] ^= 1;
  for (int k = 0; k < KINDS; ++k)
    assert(absent(kinds[k]));
  flash_model[0] ^= 1;
  /* Reads and appends stay inside the slot. */
  assert(!stm32_update_store_read(STM32_UPDATE_APP, STM32_UPDATE_3H_IMAGE_MAX, scratch, 1));
  assert(!stm32_update_store_read(STM32_UPDATE_EEPROM, STM32_UPDATE_EEPROM_BYTES - 1, scratch, 2));
  assert(!stm32_update_store_read((stm32_update_kind_t)0, 0, scratch, 1));
  assert(!stm32_update_store_read((stm32_update_kind_t)4, 0, scratch, 1));
  assert(present(STM32_UPDATE_STOCK, stock, sizeof(stock)));
}

/* What must never be committed. */
static void refused(void) {
  static uint8_t image[0x1800], bad[0x1800];
  uint8_t digest[32];
  flash_model_power_on();
  flash_model_fill(0xFF);
  flash_model_image(image, sizeof(image), 9);
  stm32_update_writer_t writer;
  /* Lengths outside the slot. */
  assert(!stm32_update_store_begin(&writer, STM32_UPDATE_APP, STM32_UPDATE_3H_IMAGE_MIN - 1));
  assert(!stm32_update_store_begin(&writer, STM32_UPDATE_STOCK, STM32_UPDATE_3H_IMAGE_MAX + 1));
  assert(!stm32_update_store_begin(&writer, STM32_UPDATE_EEPROM, STM32_UPDATE_EEPROM_BYTES - 1));
  assert(!stm32_update_store_begin(&writer, STM32_UPDATE_EEPROM, STM32_UPDATE_EEPROM_BYTES + 1));
  assert(!stm32_update_store_begin(&writer, (stm32_update_kind_t)0, 0x2000));
  /* Content that differs from the digest the caller was given. */
  flash_model_sha256(image, sizeof(image), digest);
  digest[31] ^= 1;
  assert(stm32_update_store_begin(&writer, STM32_UPDATE_APP, sizeof(image)));
  assert(stm32_update_store_append(&writer, image, sizeof(image)));
  assert(!stm32_update_store_commit(&writer, digest));
  assert(absent(STM32_UPDATE_APP));
  digest[31] ^= 1;
  /* More than was announced is not taken; less than was announced is not committed, whatever
   * digest comes with it. */
  assert(stm32_update_store_begin(&writer, STM32_UPDATE_APP, sizeof(image)));
  assert(stm32_update_store_append(&writer, image, sizeof(image) - 0x400));
  assert(!stm32_update_store_append(&writer, image, 0x401));
  uint8_t partial[32];
  flash_model_sha256(image, sizeof(image) - 0x400, partial);
  assert(!stm32_update_store_commit(&writer, partial));
  assert(absent(STM32_UPDATE_APP));
  /* What went to flash differs from what was appended: the digest of the stream is right, the
   * content read back is not. */
  assert(stm32_update_store_begin(&writer, STM32_UPDATE_APP, sizeof(image)));
  assert(stm32_update_store_append(&writer, image, sizeof(image)));
  flash_model[STM32_UPDATE_APP_OFFSET + 0x1000 + 0x900] ^= 0x01;
  assert(!stm32_update_store_commit(&writer, digest));
  assert(absent(STM32_UPDATE_APP));
  /* A write given up. */
  assert(stm32_update_store_begin(&writer, STM32_UPDATE_APP, sizeof(image)));
  assert(stm32_update_store_append(&writer, image, sizeof(image)));
  assert(!stm32_update_store_commit(&writer, NULL));
  assert(absent(STM32_UPDATE_APP));
  /* A truncated image, announced with its shortened length and the digest of what arrived. */
  assert(!store(STM32_UPDATE_APP, image, sizeof(image) - 0x400, 512));
  assert(absent(STM32_UPDATE_APP));
  /* Images the stock bootloader would refuse, start unchecked or jump out of: each with the
   * right digest of its own bytes. */
  for (unsigned kind = 0; kind < 10; ++kind) {
    memcpy(bad, image, sizeof(image));
    uint32_t length = sizeof(image);
    switch (kind) {
    case 0: /* payload changed, CRC field not */
      bad[0x700] ^= 0x10;
      break;
    case 1: /* CRC field zero: the bootloader would start it unchecked */
      memset(bad, 0, 4);
      break;
    case 2: /* header length longer than the image */
      bad[4] ^= 0x04;
      break;
    case 3: /* stack pointer outside RAM */
      bad[0x203] = 0x08;
      break;
    case 4: /* stack pointer not aligned */
      bad[0x200] = 0x02;
      break;
    case 5: /* reset vector not Thumb */
      bad[0x204] &= 0xFE;
      break;
    case 6: /* reset vector before the code */
      bad[0x204] = 0x01;
      bad[0x205] = 0xC2;
      break;
    case 7: /* reset vector past the end */
      bad[0x205] = 0xD8;
      break;
    case 8: /* not an image at all */
      memset(bad, 0xFF, sizeof(bad));
      break;
    default: {
      /* An image whose CRC really is zero, with a header that says so: consistent, and the
       * bootloader would start it unchecked. The last four bytes make the CRC of the rest zero. */
      uint32_t rest = flash_model_crc(bad + 8, length - 12);
      for (int i = 0; i < 4; ++i)
        bad[length - 4 + i] = (uint8_t)(rest >> (8 * i));
      assert(flash_model_crc(bad + 8, length - 8) == 0);
      memset(bad, 0, 4);
      break;
    }
    }
    if (kind >= 3 && kind <= 7) { /* a correct CRC over the wrong vectors */
      uint32_t crc = flash_model_crc(bad + 8, length - 8);
      for (int i = 0; i < 4; ++i)
        bad[i] = (uint8_t)(crc >> (8 * i));
    }
    for (int k = 0; k < 2; ++k) {
      assert(!store(kinds[k], bad, length, 512));
      assert(absent(kinds[k]));
    }
  }
  /* The EEPROM is not an image and is taken as it is. */
  memset(bad, 0xFF, sizeof(bad));
  static uint8_t eeprom[STM32_UPDATE_EEPROM_BYTES];
  assert(store(STM32_UPDATE_EEPROM, eeprom, sizeof(eeprom), 512));
  assert(present(STM32_UPDATE_EEPROM, eeprom, sizeof(eeprom)));
  assert(store(STM32_UPDATE_APP, image, sizeof(image), 512));
  assert(stm32_update_image_head(image, sizeof(image)));
  assert(!stm32_update_image_head(image, sizeof(image) - 4));
}

static void put32(uint8_t *bytes, uint32_t value) {
  for (int i = 0; i < 4; ++i)
    bytes[i] = (uint8_t)(value >> (8 * i));
}
static void recrc(uint8_t *image, uint32_t length) {
  put32(image, flash_model_crc(image + 8, length - 8));
}
/* A committed slot written past the store's own checks: a header with the right digest and
 * marker over whatever content is given. */
static void plant(stm32_update_kind_t kind, const uint8_t *content, uint32_t length) {
  uint32_t offset = kind == STM32_UPDATE_APP     ? STM32_UPDATE_APP_OFFSET
                    : kind == STM32_UPDATE_STOCK ? STM32_UPDATE_3H_STOCK_OFFSET
                                                 : STM32_UPDATE_3H_EEPROM_OFFSET;
  uint8_t header[52];
  memset(header, 0, sizeof(header));
  put32(header, 0x4955434Du);
  header[4] = 1;
  header[6] = (uint8_t)kind;
  put32(header + 8, length);
  flash_model_sha256(content, length, header + 12);
  put32(header + 44, flash_model_crc(header, 44));
  put32(header + 48, 0x54494D43u);
  memcpy(flash_model + offset, header, sizeof(header));
  memcpy(flash_model + offset + 0x1000, content, length);
}
static bool offered(stm32_update_kind_t kind) {
  uint32_t length, crc;
  uint8_t digest[32];
  return stm32_update_store_offer(kind, true, &length, &crc, digest);
}

/* Who made the image: this project's firmware is taken, kept and offered only with a signature
 * that verifies with the key of this image and names exactly this content; the stock backup needs
 * none. */
static void signatures(void) {
  static uint8_t image[0x2400], bad[0x2400];
  stm32_update_signed_t fields;
  flash_model_power_on();
  flash_model_fill(0xFF);
  flash_model_image(image, sizeof(image), 0x5A);
  assert(stm32_update_image_signed(image, &fields) && fields.major == 1 && fields.minor == 2 &&
         fields.patch == 3 && fields.build == 4);
  assert(stm32_update_store_admit(STM32_UPDATE_APP, image, sizeof(image)));
  assert(store(STM32_UPDATE_APP, image, sizeof(image), 1024) && offered(STM32_UPDATE_APP));
  assert(!memcmp(fields.signature, image + 0x48, 64));
  /* Every way a signature can be wrong, each image otherwise consistent: header CRC, vectors. */
  for (unsigned way = 0; way < 12; ++way) {
    uint32_t length = sizeof(image);
    bool head_shows = true; /* refused from the first bytes alone, before the store is touched */
    memcpy(bad, image, sizeof(image));
    switch (way) {
    case 0: /* unsigned: the reserved bytes as the packer leaves them */
      memset(bad + 8, 0xFF, 0x1F8);
      break;
    case 1: /* one bit of s */
      bad[0x87] ^= 0x01;
      break;
    case 2: /* one bit of r */
      bad[0x48] ^= 0x80;
      break;
    case 3: /* signed with another key */
      flash_model_sign(bad, length, FLASH_MODEL_OTHER_KEY);
      break;
    case 4: /* the signature cut short: its second half missing */
      memset(bad + 0x68, 0xFF, 0x20);
      break;
    case 5: /* a block that is not one: its magic changed */
      bad[0x08] ^= 0x01;
      break;
    case 6: /* the image cut short and its slot header made to agree */
      length -= 0x400;
      put32(bad + 4, length);
      break;
    case 7: /* a signed field changed: the version */
      bad[0x10] ^= 0x01;
      break;
    case 8: /* the code changed behind a valid signature */
      bad[0x1300] ^= 0x01;
      head_shows = false;
      break;
    case 9: /* a reserved byte after the block */
      bad[0x1FF] = 0x00;
      break;
    case 10: /* the kind of the block is not app */
      bad[0x0E] = 2;
      break;
    default: /* r and s zero: no signature at all, which no verifier may take */
      memset(bad + 0x48, 0, 0x40);
      break;
    }
    recrc(bad, length);
    assert(stm32_update_image_head(bad, length));
    assert(stm32_update_store_admit(STM32_UPDATE_APP, bad, length) == !head_shows);
    /* Not committed, and the image stored before is gone only because a write began. */
    assert(!store(STM32_UPDATE_APP, bad, length, 512));
    assert(absent(STM32_UPDATE_APP) && !offered(STM32_UPDATE_APP));
    /* Put on flash past the store's checks, it is no slot either and is never offered. */
    plant(STM32_UPDATE_APP, bad, length);
    assert(absent(STM32_UPDATE_APP) && !offered(STM32_UPDATE_APP));
    /* As the backup of the stock firmware it is what its digest says, and offered as that. */
    assert(stm32_update_store_admit(STM32_UPDATE_STOCK, bad, length));
    assert(store(STM32_UPDATE_STOCK, bad, length, 512) && present(STM32_UPDATE_STOCK, bad, length));
    assert(offered(STM32_UPDATE_STOCK));
  }
  /* The signed image again; then a firmware with another key: nothing it holds is offered. */
  assert(store(STM32_UPDATE_APP, image, sizeof(image), 1024) && offered(STM32_UPDATE_APP));
  uint8_t previous[STM32_UPDATE_KEY_BYTES];
  memcpy(previous, stm32_update_signing_key, sizeof(previous));
  flash_model_trust_new_key();
  assert(absent(STM32_UPDATE_APP) && !offered(STM32_UPDATE_APP) && offered(STM32_UPDATE_STOCK));
  /* A key that is not a point of the curve verifies nothing. */
  memset(stm32_update_signing_key, 0, sizeof(previous));
  stm32_update_signing_key[0] = 4;
  assert(absent(STM32_UPDATE_APP));
  flash_model_trust(previous);
  assert(offered(STM32_UPDATE_APP));
  /* The EEPROM backup's CRC-32C (Castagnoli): "123456789" and then 0xFF. */
  static uint8_t eeprom[STM32_UPDATE_EEPROM_BYTES];
  uint32_t crc32c = 0, reference = 0xFFFFFFFFu;
  memset(eeprom, 0xFF, sizeof(eeprom));
  memcpy(eeprom, "123456789", 9);
  assert(!stm32_update_store_eeprom_crc32c(&crc32c));
  assert(store(STM32_UPDATE_EEPROM, eeprom, sizeof(eeprom), 512));
  for (size_t i = 0; i < sizeof(eeprom); ++i) {
    reference ^= eeprom[i];
    for (int bit = 0; bit < 8; ++bit)
      reference = (reference & 1u) ? (reference >> 1) ^ 0x82F63B78u : reference >> 1;
  }
  assert(stm32_update_store_eeprom_crc32c(&crc32c) && crc32c == ~reference);
  flash_model[STM32_UPDATE_3H_EEPROM_OFFSET + 0x1000 + 5] ^= 1;
  assert(!stm32_update_store_eeprom_crc32c(&crc32c));
}

/* Power fails inside every operation of a write, with several outcomes of the torn operation.
 * Afterwards the slot is absent, or it is one of the two complete contents; the other slots are
 * what they were; and the same write, repeated, succeeds. */
static void power_cuts(void) {
  static uint8_t old_app[0x2400], new_app[0x1C04], stock[0x3000], eeprom[STM32_UPDATE_EEPROM_BYTES];
  static uint8_t before[FLASH_MODEL_BYTES];
  flash_model_image(old_app, sizeof(old_app), 0x41);
  flash_model_image(new_app, sizeof(new_app), 0x42);
  flash_model_image(stock, sizeof(stock), 0x43);
  memset(eeprom, 0x5A, sizeof(eeprom));
  unsigned outcomes[3] = {0, 0, 0};
  for (int target = 0; target < KINDS; ++target) {
    const stm32_update_kind_t kind = kinds[target];
    const uint8_t *old_content = kind == STM32_UPDATE_EEPROM ? eeprom : old_app;
    const uint32_t old_length = kind == STM32_UPDATE_EEPROM ? sizeof(eeprom) : sizeof(old_app);
    static uint8_t new_eeprom[STM32_UPDATE_EEPROM_BYTES];
    memset(new_eeprom, 0xA5, sizeof(new_eeprom));
    const uint8_t *new_content = kind == STM32_UPDATE_EEPROM ? new_eeprom : new_app;
    const uint32_t new_length = kind == STM32_UPDATE_EEPROM ? sizeof(new_eeprom) : sizeof(new_app);
    flash_model_power_on();
    flash_model_fill(0xFF);
    assert(store(STM32_UPDATE_APP, old_app, sizeof(old_app), 256));
    assert(store(STM32_UPDATE_STOCK, kind == STM32_UPDATE_STOCK ? old_app : stock,
                 kind == STM32_UPDATE_STOCK ? sizeof(old_app) : sizeof(stock), 256));
    assert(store(STM32_UPDATE_EEPROM, eeprom, sizeof(eeprom), 256));
    memcpy(before, flash_model, sizeof(before));
    /* Count the operations of an undisturbed write. */
    flash_model_state.fail_at = 1000000;
    assert(store(kind, new_content, new_length, 256));
    unsigned operations = flash_model_state.operations;
    assert(operations > 10);
    for (unsigned cut = 1; cut <= operations; ++cut)
      for (uint32_t seed = 1; seed <= 12; ++seed) {
        memcpy(flash_model, before, sizeof(before));
        flash_model_power_on();
        flash_model_state.seed = seed * 2654435761u + cut;
        flash_model_state.fail_at = cut;
        assert(!store(kind, new_content, new_length, 256));
        assert(flash_model_state.dead);
        flash_model_power_on();
        if (present(kind, new_content, new_length))
          ++outcomes[2]; /* only when the marker itself was the torn write */
        else if (absent(kind))
          ++outcomes[0];
        else {
          assert(present(kind, old_content, old_length));
          ++outcomes[1];
        }
        for (int k = 0; k < KINDS; ++k)
          if (kinds[k] != kind)
            assert(stm32_update_store_verify(kinds[k], NULL, NULL));
        if (kind != STM32_UPDATE_STOCK)
          assert(present(STM32_UPDATE_STOCK, stock, sizeof(stock)));
        /* Outside the slot being written not one byte changed. */
        uint32_t from = kind == STM32_UPDATE_APP     ? STM32_UPDATE_APP_OFFSET
                        : kind == STM32_UPDATE_STOCK ? STM32_UPDATE_3H_STOCK_OFFSET
                                                     : STM32_UPDATE_3H_EEPROM_OFFSET;
        uint32_t to = kind == STM32_UPDATE_APP     ? STM32_UPDATE_3H_STOCK_OFFSET
                      : kind == STM32_UPDATE_STOCK ? STM32_UPDATE_3H_EEPROM_OFFSET
                                                   : STM32_UPDATE_3H_STORE_END;
        assert(!memcmp(flash_model, before, from));
        assert(!memcmp(flash_model + to, before + to, FLASH_MODEL_BYTES - to));
        /* Repeating the write over the air is the whole recovery. */
        assert(store(kind, new_content, new_length, 256));
        assert(present(kind, new_content, new_length));
      }
  }
  /* The sweep met all three outcomes. */
  assert(outcomes[0] && outcomes[1] && outcomes[2]);

  /* The same for the first write on a partition full of foreign content: a failure anywhere in
   * the one-time erase or in the label leaves no slot, and the next write starts over. */
  for (unsigned cut = 1; cut <= 262; cut += (cut < 6 || cut > 250) ? 1 : 17)
    for (uint32_t seed = 1; seed <= 4; ++seed) {
      flash_model_random(cut * 31 + seed);
      flash_model_power_on();
      flash_model_state.fail_at = cut;
      bool stored = store(STM32_UPDATE_APP, new_app, sizeof(new_app), 512);
      assert(stored == !flash_model_state.dead);
      flash_model_power_on();
      for (int k = 1; k < KINDS; ++k)
        assert(absent(kinds[k]));
      assert(stored
                 ? present(STM32_UPDATE_APP, new_app, sizeof(new_app))
                 : absent(STM32_UPDATE_APP) || present(STM32_UPDATE_APP, new_app, sizeof(new_app)));
      assert(store(STM32_UPDATE_APP, new_app, sizeof(new_app), 512));
      assert(present(STM32_UPDATE_APP, new_app, sizeof(new_app)));
    }
}

/* An image signed by tools/sign-mcu-image.py, with the point of its key (130 hexadecimal digits):
 * the firmware's code takes what the tool signs, and only with that key. */
static void signed_by_the_tool(const char *path, const char *point) {
  static uint8_t image[STM32_UPDATE_3H_IMAGE_MAX];
  uint8_t key[STM32_UPDATE_KEY_BYTES];
  FILE *file = fopen(path, "rb");
  assert(file);
  size_t length = fread(image, 1, sizeof(image), file);
  fclose(file);
  assert(strlen(point) == 2 * sizeof(key));
  for (size_t i = 0; i < sizeof(key); ++i) {
    unsigned byte;
    assert(sscanf(point + 2 * i, "%2x", &byte) == 1);
    key[i] = (uint8_t)byte;
  }
  flash_model_power_on();
  flash_model_fill(0xFF);
  flash_model_trust(key);
  assert(stm32_update_store_admit(STM32_UPDATE_APP, image, (uint32_t)length));
  assert(store(STM32_UPDATE_APP, image, (uint32_t)length, 1024) && offered(STM32_UPDATE_APP));
  flash_model_trust_new_key();
  assert(!stm32_update_store_admit(STM32_UPDATE_APP, image, (uint32_t)length));
  assert(absent(STM32_UPDATE_APP));
  printf("stm32 update store: the tool's signature verifies here\n");
}

int main(int argc, char **argv) {
  if (argc == 3) {
    signed_by_the_tool(argv[1], argv[2]);
    return 0;
  }
  assert(stm32_update_crc(0, (const uint8_t *)"123456789", 9) ==
         flash_model_crc((const uint8_t *)"123456789", 9));
  assert(stm32_update_crc(0, (const uint8_t *)"123456789", 9) == 0x2DFD2D88u);
  empty_and_foreign();
  three_slots();
  refused();
  signatures();
  power_cuts();
  printf("stm32 update store: ok\n");
  return 0;
}
