/* The steps the owner of the UART takes for an MCU update (main/stm32_update_link.c), from the
 * verified image in the store to the firmware the MCU starts. Every MCU is on MIIO: the sender
 * answers its poll with `down update_fw` and the stock bootloader takes the image (a model of it).
 * The UART, the port lock and the task around these steps are main/mcu_port.c and are not run. */
#include "stm32_update_link.h"
#include "stm32_update_store.h"
#include "support/stm32_update/bootloader_model.h"
#include "support/stm32_update/flash_model.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static mcu_model_t mcu; /* flash and bootloader of the STM32 */
static uint8_t app[0x6404], stock[0x5204];
static uint64_t now;
static unsigned writes;

static int write_uart(const void *data, size_t size) {
  ++writes;
  mcu_model_rx(&mcu, data, size, (uint32_t)now);
  return 1;
}

static stm32_update_link_phase_t run(stm32_update_link_t *update, stm32_update_kind_t *kind,
                                     bool without_backup) {
  stm32_update_begin_t begin;
  stm32_update_link_phase_t phase;
  memset(update, 0, sizeof *update);
  writes = 0;
  /* What the job does before it asks for the UART. */
  assert(stm32_update_link_describe(update, *kind, without_backup, &begin));
  update->source = stm32_update_store_source;
  update->context = kind;
  update->begin = begin;
  phase = stm32_update_link_prepare(update, (uint32_t)now);
  assert(phase == STM32_UPDATE_LINK_TRANSFER);
  for (uint64_t end = now + 300000; now < end; now += 5) {
    mcu_model_tick(&mcu, (uint32_t)now);
    for (unsigned guard = 0; guard < 64; ++guard) {
      uint8_t bytes[sizeof(mcu.out)];
      size_t size = mcu.out_length;
      memcpy(bytes, mcu.out, size);
      mcu.out_length = 0;
      if (stm32_update_link_turn(update, bytes, size, (uint32_t)now, write_uart))
        phase = STM32_UPDATE_LINK_ENDED;
      if (!mcu.out_length)
        break;
    }
    if (phase == STM32_UPDATE_LINK_ENDED)
      break;
  }
  /* Let the MCU settle: the bootloader's copy and start, or the end of its window. */
  for (uint64_t end = now + 60000; now < end; now += 5)
    mcu_model_tick(&mcu, (uint32_t)now);
  mcu.out_length = 0;
  return phase;
}

static void put(stm32_update_kind_t kind, const uint8_t *image, uint32_t length) {
  stm32_update_writer_t writer;
  uint8_t digest[32];
  flash_model_sha256(image, length, digest);
  assert(stm32_update_store_begin(&writer, kind, length) &&
         stm32_update_store_append(&writer, image, length) &&
         stm32_update_store_commit(&writer, digest));
}

/* What the MCU tells after the transfer (docs/MIIO_EXTENSIONS.md section 7). */
static void boot_after_transfer(const stm32_update_link_t *sent) {
  char version[24];
  const stm32_update_begin_t *b = &sent->begin;
  stm32_update_version_text(b, version, sizeof version);
  assert(!strcmp(version, "1.2.3+00000004"));
  static const struct {
    const char *what;
    bool way_back, miio_ready;
    miot_ext_state_t ext;
    bool has_image, same_len, same_crc, same_version;
    stm32_update_boot_t want;
  } cases[] = {
      {"nothing yet", false, false, MIOT_EXT_UNKNOWN, false, 0, 0, 0, STM32_UPDATE_BOOT_WAITING},
      {"MIIO only", false, true, MIOT_EXT_PROBING, false, 0, 0, 0, STM32_UPDATE_BOOT_OBSERVED},
      {"armed, report pending", false, true, MIOT_EXT_ARMED, false, 0, 0, 0,
       STM32_UPDATE_BOOT_OBSERVED},
      {"the image sent", false, true, MIOT_EXT_ARMED, true, 1, 1, 1, STM32_UPDATE_BOOT_CONFIRMED},
      {"another length", false, true, MIOT_EXT_ARMED, true, 0, 1, 1, STM32_UPDATE_BOOT_MISMATCH},
      {"another CRC", false, true, MIOT_EXT_ARMED, true, 1, 0, 1, STM32_UPDATE_BOOT_MISMATCH},
      {"another version", false, true, MIOT_EXT_ARMED, true, 1, 1, 0, STM32_UPDATE_BOOT_MISMATCH},
      {"stock answers", false, true, MIOT_EXT_ABSENT, false, 0, 0, 0, STM32_UPDATE_BOOT_MISMATCH},
      {"way back, stock answers", true, true, MIOT_EXT_ABSENT, false, 0, 0, 0,
       STM32_UPDATE_BOOT_OBSERVED},
      {"way back, ours still runs", true, true, MIOT_EXT_ARMED, true, 1, 1, 1,
       STM32_UPDATE_BOOT_MISMATCH},
  };
  for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
    stm32_update_link_t update = *sent;
    stm32_update_mcu_t m;
    memset(&m, 0, sizeof m);
    update.way_back = cases[i].way_back;
    update.boot = STM32_UPDATE_BOOT_WAITING;
    m.miio_ready = cases[i].miio_ready;
    m.ext = cases[i].ext;
    m.has_image = cases[i].has_image;
    m.image_len = b->len + (cases[i].same_len ? 0 : 4);
    m.image_crc32 = b->crc32 ^ (cases[i].same_crc ? 0 : 1);
    if (cases[i].has_image)
      snprintf(m.version, sizeof m.version, "%s", cases[i].same_version ? version : "1.2.4+00000004");
    if (stm32_update_link_observe(&update, &m) != cases[i].want) {
      fprintf(stderr, "%s: %d\n", cases[i].what, (int)update.boot);
      assert(0);
    }
    /* A verdict stands. */
    if (cases[i].want == STM32_UPDATE_BOOT_CONFIRMED || cases[i].want == STM32_UPDATE_BOOT_MISMATCH) {
      m.ext = MIOT_EXT_UNKNOWN;
      assert(stm32_update_link_observe(&update, &m) == cases[i].want);
    }
  }
  /* Before the end of a transfer nothing has run. */
  {
    stm32_update_link_t update = *sent;
    stm32_update_mcu_t m = {.miio_ready = true, .ext = MIOT_EXT_ARMED};
    update.sender.phase = STM32_UPDATE_BLOCKS;
    assert(stm32_update_link_observe(&update, &m) == STM32_UPDATE_BOOT_NOT_RUN);
  }
}

int main(void) {
  stm32_update_link_t update;
  stm32_update_kind_t kind;
  uint8_t digest[32];
  flash_model_image(app, sizeof(app), 0x31);
  flash_model_image(stock, sizeof(stock), 0x32);
  flash_model_power_on();
  flash_model_fill(0xFF);
  put(STM32_UPDATE_APP, app, sizeof(app));
  put(STM32_UPDATE_STOCK, stock, sizeof(stock));
  now = 1000;

  /* First installation: a stock MCU on MIIO. The sender answers the poll, and the bootloader
   * installs this project's firmware. */
  mcu_model_init(&mcu, stock, sizeof(stock), MCU_APP_ENTERS);
  kind = STM32_UPDATE_APP;
  assert(run(&update, &kind, false) == STM32_UPDATE_LINK_ENDED);
  assert(update.sender.phase == STM32_UPDATE_SENT && writes);
  assert(mcu_model_runs(&mcu, app, sizeof(app)) && mcu.installs == 1);
  /* What describe() gave: the length, the bootloader's CRC, the digest, the block's version. */
  assert(update.begin.kind == STM32_UPDATE_APP && update.begin.len == sizeof(app));
  assert(update.begin.crc32 == flash_model_crc(app + 8, sizeof(app) - 8));
  flash_model_sha256(app, sizeof(app), digest);
  assert(!memcmp(update.begin.sha256, digest, 32));
  assert(update.begin.has_version && update.begin.major == 1 && update.begin.minor == 2 &&
         update.begin.patch == 3 && update.begin.build == 4);
  boot_after_transfer(&update);

  /* An update of this project's firmware: the same stock path, nothing else asked first. */
  mcu_model_init(&mcu, app, sizeof(app), MCU_APP_ENTERS);
  kind = STM32_UPDATE_APP;
  assert(run(&update, &kind, false) == STM32_UPDATE_LINK_ENDED);
  assert(update.sender.phase == STM32_UPDATE_SENT && mcu_model_runs(&mcu, app, sizeof(app)));

  /* The way back: no EEPROM backup is stored and nothing is asked about the EEPROM; it goes
   * through like any update (docs/MCU_UPDATE.md, "The EEPROM on the way back"). */
  mcu_model_init(&mcu, app, sizeof(app), MCU_APP_ENTERS);
  kind = STM32_UPDATE_STOCK;
  assert(run(&update, &kind, false) == STM32_UPDATE_LINK_ENDED);
  assert(update.way_back && update.eeprom == STM32_UPDATE_EEPROM_NOT_CHECKED);
  assert(update.sender.phase == STM32_UPDATE_SENT && !update.begin.has_version);
  assert(mcu_model_runs(&mcu, stock, sizeof(stock)) && mcu.installs == 1);

  /* An MCU that refuses `update_fw`, or does not poll: the bootloader never starts, nothing
   * changes. */
  for (int app_kind = MCU_APP_REFUSES; app_kind <= MCU_APP_SILENT; ++app_kind) {
    unsigned installs;
    mcu_model_init(&mcu, stock, sizeof(stock), (mcu_app_t)app_kind);
    installs = mcu.installs;
    kind = STM32_UPDATE_APP;
    assert(run(&update, &kind, false) == STM32_UPDATE_LINK_ENDED);
    assert(update.sender.phase != STM32_UPDATE_SENT && !stm32_update_sender_started(&update.sender));
    assert(mcu.installs == installs && mcu_model_runs(&mcu, stock, sizeof(stock)));
  }
  printf("stm32 update link: ok\n");
  return 0;
}
