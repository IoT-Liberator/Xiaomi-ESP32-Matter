#include "stm32_update_link.h"

#include <stdio.h>
#include <string.h>

bool stm32_update_link_describe(stm32_update_link_t *update, stm32_update_kind_t kind,
                                bool without_backup, stm32_update_begin_t *begin) {
  uint8_t head[STM32_UPDATE_SIGNED_OFFSET + STM32_UPDATE_SIGNED_BYTES];
  stm32_update_signed_t fields;
  memset(begin, 0, sizeof *begin);
  if (!stm32_update_store_offer(kind, without_backup, &begin->len, &begin->crc32, begin->sha256))
    return false;
  begin->kind = kind;
  uint32_t start;
  begin->sent = stm32_update_store_payload(kind, begin->len, &start);
  /* The block verified with the image a moment ago; the stock image has none. */
  if (kind == STM32_UPDATE_APP && stm32_update_store_read(kind, 0, head, sizeof(head)) &&
      stm32_update_image_signed(head, &fields)) {
    begin->has_version = true;
    begin->major = fields.major;
    begin->minor = fields.minor;
    begin->patch = fields.patch;
    begin->build = fields.build;
  }
  update->way_back = kind == STM32_UPDATE_STOCK;
  update->eeprom = STM32_UPDATE_EEPROM_NOT_CHECKED;
  return true;
}

void stm32_update_version_text(const stm32_update_begin_t *begin, char *out, size_t size) {
  snprintf(out, size, "%u.%u.%u+%08lx", (unsigned)begin->major, (unsigned)begin->minor,
           (unsigned)begin->patch, (unsigned long)begin->build);
}

stm32_update_link_phase_t stm32_update_link_prepare(stm32_update_link_t *update, uint32_t now_ms) {
  /* From here on the UART is the sender's: the MIIO engine sees no byte until it has finished.
   * The MCU is polling: the sender answers its next `get_down` with `down update_fw`. */
  update->boot = STM32_UPDATE_BOOT_NOT_RUN;
  stm32_update_sender_start(&update->sender, update->begin.sent, update->source, update->context,
                            now_ms);
  return STM32_UPDATE_LINK_TRANSFER;
}

bool stm32_update_link_turn(stm32_update_link_t *update, const uint8_t *rx, size_t size,
                            uint32_t now_ms, int (*write_fn)(const void *, size_t)) {
  uint8_t tx[STM32_UPDATE_TX_MAX];
  size_t used = 0;
  size_t tx_size = 0;
  do {
    used += stm32_update_sender_step(&update->sender, rx + used, size - used, now_ms, tx, &tx_size);
    /* A write that fails is a block the receiver does not get: the sender's clock repeats it. */
    if (tx_size)
      (void)write_fn(tx, tx_size);
  } while (used < size);
  return update->sender.phase >= STM32_UPDATE_SENT;
}

stm32_update_boot_t stm32_update_link_observe(stm32_update_link_t *update,
                                              const stm32_update_mcu_t *mcu) {
  const stm32_update_begin_t *begin = &update->begin;
  char want[24];
  if (update->sender.phase != STM32_UPDATE_SENT)
    return update->boot = STM32_UPDATE_BOOT_NOT_RUN;
  /* A verdict stands: what was seen to be another image does not become this one. */
  if (update->boot == STM32_UPDATE_BOOT_MISMATCH || update->boot == STM32_UPDATE_BOOT_CONFIRMED)
    return update->boot;
  if (mcu->refused)
    return update->boot = STM32_UPDATE_BOOT_MISMATCH; /* the application from before goes on */
  if (mcu->ext == MIOT_EXT_ARMED) {
    if (update->way_back)
      return update->boot = STM32_UPDATE_BOOT_MISMATCH; /* this project's firmware still runs */
    /* The 4 Pro application reports no image (91:4), only its version. */
    if ((!PURIFIER_COMPANION && !mcu->has_image) || !mcu->version[0])
      return update->boot = STM32_UPDATE_BOOT_OBSERVED; /* its report is still being read */
    stm32_update_version_text(begin, want, sizeof want);
    if ((!PURIFIER_COMPANION &&
         (mcu->image_len != begin->len || mcu->image_crc32 != begin->crc32)) ||
        (begin->has_version && strcmp(mcu->version, want)))
      return update->boot = STM32_UPDATE_BOOT_MISMATCH;
    return update->boot = STM32_UPDATE_BOOT_CONFIRMED;
  }
  if (mcu->ext == MIOT_EXT_ABSENT)
    return update->boot =
               update->way_back ? STM32_UPDATE_BOOT_OBSERVED : STM32_UPDATE_BOOT_MISMATCH;
  if (mcu->miio_ready)
    return update->boot = STM32_UPDATE_BOOT_OBSERVED;
  if (update->boot != STM32_UPDATE_BOOT_OBSERVED)
    update->boot = STM32_UPDATE_BOOT_WAITING;
  return update->boot;
}
