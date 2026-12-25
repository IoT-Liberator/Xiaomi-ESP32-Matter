#pragma once
/* The 3H ESP32 build with MIIO extensions accepts controller images over authenticated
 * LAN and offers them to the original STM32 bootloader. See docs/MIIO_LAN.md for the
 * request fields and docs/MCU_UPDATE.md for transfer and boot status. */
#include "stm32_update_store.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Why the last job ended, as `mcu.get_update` reports it. Append only. */
typedef enum {
  STM32_UPDATE_DONE = 0,   /* stored; for an install, the end of the transfer was acknowledged */
  STM32_UPDATE_E_BUSY = 1, /* another update, or the MCU link, holds the unit */
  STM32_UPDATE_E_DOWNLOAD = 2, /* no connection, no answer, wrong length, or time ran out */
  STM32_UPDATE_E_FORMAT = 3,   /* what the URL serves does not start like the image asked for */
  STM32_UPDATE_E_STORE = 4,    /* the flash could not be erased or written */
  STM32_UPDATE_E_VERIFY = 5,   /* the content is not the digest given, or not a whole image */
  STM32_UPDATE_E_KEPT = 6,     /* a backup is stored and the request did not ask to replace it */
  STM32_UPDATE_E_NOTHING = 7,  /* no stored image that verifies, or no backup beside it */
  STM32_UPDATE_E_WAIT = 8,     /* a transfer was cut short: the bootloader's session must end */
  STM32_UPDATE_E_REFUSED = 9,  /* the MCU did not take the update and runs as before */
  STM32_UPDATE_E_NOT_STARTED = 10, /* the bootloader never asked for the image: nothing changed */
  STM32_UPDATE_E_TRANSFER = 11,    /* the transfer started and did not finish */
  STM32_UPDATE_E_UNCONFIRMED = 12, /* every block was taken, the end was not acknowledged */
  STM32_UPDATE_E_SIGNATURE = 13,   /* this project's firmware without a signature of our key */
  STM32_UPDATE_E_EEPROM = 14,      /* reserved, no EEPROM check during restore */
} stm32_update_result_t;

/* Fetches `url` into the store slot of `kind`: bounded chunks, a running digest, nothing
 * committed unless the content has `sha256` and, for an MCU image, is a consistent slot image.
 * Blocking; `progress` is called with 0 to 100. */
stm32_update_result_t stm32_update_fetch(const char *url, stm32_update_kind_t kind,
                                         const uint8_t sha256[32], bool replace,
                                         void (*progress)(unsigned percent));

/* Starts a job. `url` with `sha256_hex` (64 digits) fetches into `kind` first; NULL uses what
 * is stored. `install` then offers the image to the MCU. False when the request cannot be
 * taken now or is malformed. */
bool stm32_update_start(const char *url, const char *sha256_hex, stm32_update_kind_t kind,
                        bool install, bool replace, bool without_backup);
/* Fetches the controller firmware of this application's release for this purifier into the slot
 * `app`. The signature, the product kind and the version decide, not a digest. When there is none,
 * the state is idle again and only the last result tells. */
bool stm32_update_start_release(void);
/* 4 Pro: takes up an update that a restart or a power cut interrupted. Call once the MCU link
 * runs. Does nothing without a record of one, or when the MCU has a running application. */
void stm32_update_resume(void);
/* Returns "downloading", "installing" or "failed", and NULL while idle. */
const char *stm32_update_state(void);
unsigned stm32_update_progress(void);
stm32_update_result_t stm32_update_last_result(void);
/* Always STM32_UPDATE_EEPROM_NOT_CHECKED. Restoring the stock MCU application
 * leaves the EEPROM untouched (docs/MCU_UPDATE.md). */
stm32_update_eeprom_t stm32_update_eeprom_check(void);
/* What the MCU started after the last install's transfer (stm32_update_store.h), as
 * `mcu.get_update` reports it in `boot`. A result of STM32_UPDATE_DONE for an install says only
 * that the bootloader acknowledged the end of the transfer. */
stm32_update_boot_t stm32_update_boot(void);

#ifdef __cplusplus
}
#endif
