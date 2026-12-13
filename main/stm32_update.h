#pragma once
/* MCU images over the authenticated LAN and to the STM32 (docs/MIIO_LAN.md, "MCU images";
 * docs/STORAGE_MAP.md, "MCU image store"). Only in the image for a product whose MCU runs this
 * project's firmware (docs/rust-rewrite/BUILD_TARGETS.md). */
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
  STM32_UPDATE_E_EEPROM = 14,      /* way back: the EEPROM differs from its backup, no override */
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
/* "downloading", "installing" or "failed"; NULL when no MCU job runs or failed last. */
const char *stm32_update_state(void);
unsigned stm32_update_progress(void);
stm32_update_result_t stm32_update_last_result(void);
/* What the MCU said about its EEPROM, against the stored backup, before the last way back
 * (stm32_update_store.h). Not reported over the LAN yet. */
stm32_update_eeprom_t stm32_update_eeprom_check(void);
/* What the MCU started after the last install's transfer (stm32_update_store.h), as
 * `mcu.get_update` reports it in `boot`. A result of STM32_UPDATE_DONE for an install says only
 * that the bootloader acknowledged the end of the transfer. */
stm32_update_boot_t stm32_update_boot(void);

#ifdef __cplusplus
}
#endif
